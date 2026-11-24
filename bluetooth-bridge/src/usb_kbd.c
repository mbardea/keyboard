/* SPDX-License-Identifier: Apache-2.0 */
/*
 * USB device side: one merged HID keyboard (NKRO bitmap + consumer keys + LED
 * output), 8-byte boot report when the host selects boot protocol.
 *
 * Uses the new USB device stack with its own device setup (samples' helpers
 * are not meant for applications).
 */
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/usb/usb_buf.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/usb/class/usbd_hid.h>
#include <zephyr/logging/log.h>

#include "bridge.h"

LOG_MODULE_REGISTER(usb_kbd, LOG_LEVEL_INF);

#define RID_KBD      1 /* input: modifiers + key bitmap; output: LEDs */
#define RID_CONSUMER 2

#define KBD_REPORT_LEN  (1 + 1 + BRIDGE_KEY_BITMAP_LEN)
#define CONS_REPORT_LEN (1 + 2 * BRIDGE_CONSUMER_SLOTS)
#define BOOT_REPORT_LEN 8

BUILD_ASSERT(BRIDGE_KEY_BITMAP_LEN == 21, "report descriptor below assumes 168 key bits");
BUILD_ASSERT(BRIDGE_CONSUMER_SLOTS == 4, "report descriptor below assumes 4 consumer slots");

static const uint8_t report_desc[] = {
	0x05, 0x01,             /* Usage Page (Generic Desktop) */
	0x09, 0x06,             /* Usage (Keyboard) */
	0xA1, 0x01,             /* Collection (Application) */
	0x85, RID_KBD,          /*   Report ID */
	0x05, 0x07,             /*   Usage Page (Keyboard) */
	0x19, 0xE0, 0x29, 0xE7, /*   Usage Min/Max (modifiers) */
	0x15, 0x00, 0x25, 0x01, /*   Logical 0..1 */
	0x75, 0x01, 0x95, 0x08, /*   8 x 1 bit */
	0x81, 0x02,             /*   Input (Data,Var,Abs) */
	0x05, 0x08,             /*   Usage Page (LEDs) */
	0x19, 0x01, 0x29, 0x05, /*   Usage Min/Max (Num..Kana) */
	0x75, 0x01, 0x95, 0x05, /*   5 x 1 bit */
	0x91, 0x02,             /*   Output (Data,Var,Abs) */
	0x75, 0x03, 0x95, 0x01, /*   3 bits padding */
	0x91, 0x03,             /*   Output (Const,Var,Abs) */
	0x05, 0x07,             /*   Usage Page (Keyboard) */
	0x19, 0x00, 0x29, 0xA7, /*   Usage Min/Max (0..0xA7) */
	0x15, 0x00, 0x25, 0x01, /*   Logical 0..1 */
	0x75, 0x01, 0x95, 0xA8, /*   168 x 1 bit */
	0x81, 0x02,             /*   Input (Data,Var,Abs): key bitmap */
	0xC0,                   /* End Collection */
	0x05, 0x0C,             /* Usage Page (Consumer) */
	0x09, 0x01,             /* Usage (Consumer Control) */
	0xA1, 0x01,             /* Collection (Application) */
	0x85, RID_CONSUMER,     /*   Report ID */
	0x15, 0x00,             /*   Logical Min 0 */
	0x26, 0xFF, 0x03,       /*   Logical Max 0x3FF */
	0x19, 0x00,             /*   Usage Min 0 */
	0x2A, 0xFF, 0x03,       /*   Usage Max 0x3FF */
	0x75, 0x10, 0x95, 0x04, /*   4 x 16 bit */
	0x81, 0x00,             /*   Input (Data,Array,Abs) */
	0xC0,                   /* End Collection */
};

USBD_DEVICE_DEFINE(bridge_usbd, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)),
		   0x1209, 0x0001); /* pid.codes test ID, personal use */

USBD_DESC_LANG_DEFINE(bridge_lang);
USBD_DESC_MANUFACTURER_DEFINE(bridge_mfr, "nRF52840 BLE bridge");
USBD_DESC_PRODUCT_DEFINE(bridge_product, "BLE Keyboard Bridge");
USBD_DESC_SERIAL_NUMBER_DEFINE(bridge_sn);
USBD_DESC_CONFIG_DEFINE(bridge_fs_cfg_desc, "FS Configuration");
USBD_CONFIGURATION_DEFINE(bridge_fs_config, USB_SCD_REMOTE_WAKEUP, 100, &bridge_fs_cfg_desc);

static const struct device *hid_dev;
static usb_kbd_leds_cb_t leds_cb;

UDC_STATIC_BUF_DEFINE(tx_buf, 32);

static struct k_spinlock lock;
static struct kbd_state cur;
static bool kbd_dirty, cons_dirty;
static bool iface_ready, inflight, boot_protocol, suspended;
static uint8_t leds;
static uint32_t idle_ms;

enum tx_kind { TX_NONE, TX_KBD, TX_CONS };

static void tx_work_fn(struct k_work *work);
static K_WORK_DEFINE(tx_work, tx_work_fn);

/* Callers hold @c lock (or pass a private copy). */
static size_t build_kbd(const struct kbd_state *s, bool boot, uint8_t *out)
{
	if (!boot) {
		out[0] = RID_KBD;
		out[1] = s->mods;
		memcpy(&out[2], s->keys, BRIDGE_KEY_BITMAP_LEN);
		return KBD_REPORT_LEN;
	}

	/* 8-byte boot report: modifiers, reserved, 6 keys (rollover error if more) */
	int n = 0;

	memset(out, 0, BOOT_REPORT_LEN);
	out[0] = s->mods;
	for (int u = 4; u <= BRIDGE_KEY_MAX_USAGE; u++) {
		if (!(s->keys[u / 8] & BIT(u % 8))) {
			continue;
		}
		if (n == 6) {
			memset(&out[2], 0x01, 6);
			break;
		}
		out[2 + n++] = u;
	}
	return BOOT_REPORT_LEN;
}

static size_t build_consumer(const struct kbd_state *s, uint8_t *out)
{
	out[0] = RID_CONSUMER;
	for (int i = 0; i < BRIDGE_CONSUMER_SLOTS; i++) {
		sys_put_le16(s->consumer[i], &out[1 + 2 * i]);
	}
	return CONS_REPORT_LEN;
}

static bool any_pressed(const struct kbd_state *s)
{
	if (s->mods) {
		return true;
	}
	for (int i = 0; i < BRIDGE_KEY_BITMAP_LEN; i++) {
		if (s->keys[i]) {
			return true;
		}
	}
	for (int i = 0; i < BRIDGE_CONSUMER_SLOTS; i++) {
		if (s->consumer[i]) {
			return true;
		}
	}
	return false;
}

static void tx_work_fn(struct k_work *work)
{
	size_t len = 0;
	bool wake = false;
	enum tx_kind kind = TX_NONE;

	ARG_UNUSED(work);

	K_SPINLOCK(&lock) {
		if (!iface_ready || inflight) {
			/* wait for iface_ready / input_report_done */
		} else if (suspended) {
			wake = any_pressed(&cur) && (kbd_dirty || cons_dirty);
		} else if (kbd_dirty) {
			len = build_kbd(&cur, boot_protocol, tx_buf);
			kbd_dirty = false; /* cleared together with the snapshot */
			kind = TX_KBD;
			inflight = true;
		} else if (cons_dirty && !boot_protocol) {
			len = build_consumer(&cur, tx_buf);
			cons_dirty = false;
			kind = TX_CONS;
			inflight = true;
		} else if (cons_dirty) {
			cons_dirty = false; /* no consumer keys in boot protocol */
		}
	}

	if (wake) {
		int err = usbd_wakeup_request(&bridge_usbd);

		if (err) {
			LOG_WRN("Remote wakeup request failed (%d)", err);
		}
	}

	if (len) {
		int err = hid_device_submit_report(hid_dev, len, tx_buf);

		if (err) {
			LOG_WRN("HID submit failed (%d)", err);
			K_SPINLOCK(&lock) {
				inflight = false;
				if (kind == TX_KBD) {
					kbd_dirty = true;
				} else {
					cons_dirty = true;
				}
			}
		}
	}
}

void usb_kbd_publish(const struct kbd_state *merged)
{
	bool kick = false;

	K_SPINLOCK(&lock) {
		if (cur.mods != merged->mods ||
		    memcmp(cur.keys, merged->keys, sizeof(cur.keys)) != 0) {
			kbd_dirty = true;
		}
		if (memcmp(cur.consumer, merged->consumer, sizeof(cur.consumer)) != 0) {
			cons_dirty = true;
		}
		cur = *merged;
		kick = kbd_dirty || cons_dirty;
	}

	if (kick) {
		k_work_submit(&tx_work);
	}
}

void usb_kbd_get_status(struct usb_kbd_status *st)
{
	K_SPINLOCK(&lock) {
		st->configured = iface_ready;
		st->suspended = suspended;
		st->boot_protocol = boot_protocol;
	}
}

uint8_t usb_kbd_get_leds(void)
{
	return leds;
}

/* ---- HID class callbacks (USB stack thread, must not block) ---- */

static void iface_ready_cb(const struct device *dev, const bool ready)
{
	LOG_INF("HID interface %s", ready ? "ready" : "not ready");

	K_SPINLOCK(&lock) {
		iface_ready = ready;
		inflight = false;
		kbd_dirty = cons_dirty = ready;
	}
	if (ready) {
		k_work_submit(&tx_work);
	}
}

static int get_report_cb(const struct device *dev, const uint8_t type, const uint8_t id,
			 const uint16_t len, uint8_t *const buf)
{
	uint8_t tmp[32];
	size_t n;

	if (type != HID_REPORT_TYPE_INPUT) {
		return -ENOTSUP;
	}

	K_SPINLOCK(&lock) {
		if (id == RID_CONSUMER && !boot_protocol) {
			n = build_consumer(&cur, tmp);
		} else {
			n = build_kbd(&cur, boot_protocol, tmp);
		}
	}

	n = MIN(n, len);
	memcpy(buf, tmp, n);
	return n;
}

static int set_report_cb(const struct device *dev, const uint8_t type, const uint8_t id,
			 const uint16_t len, const uint8_t *const buf)
{
	uint8_t val;

	if (type != HID_REPORT_TYPE_OUTPUT || len == 0) {
		return -ENOTSUP;
	}

	/* With report IDs the ID may lead the data stage. */
	val = (id != 0 && len >= 2 && buf[0] == id) ? buf[1] : buf[0];
	val &= 0x1F;

	LOG_INF("LEDs 0x%02x", val);
	leds = val;
	if (leds_cb) {
		leds_cb(val);
	}
	return 0;
}

static void set_idle_cb(const struct device *dev, const uint8_t id, const uint32_t duration)
{
	LOG_INF("Set idle %u: %u ms", id, duration);
	idle_ms = duration;
}

static uint32_t get_idle_cb(const struct device *dev, const uint8_t id)
{
	return idle_ms;
}

static void set_protocol_cb(const struct device *dev, const uint8_t proto)
{
	LOG_INF("Protocol: %s", proto == HID_PROTOCOL_BOOT ? "boot" : "report");

	K_SPINLOCK(&lock) {
		boot_protocol = (proto == HID_PROTOCOL_BOOT);
		kbd_dirty = cons_dirty = true;
	}
	k_work_submit(&tx_work);
}

static void input_report_done_cb(const struct device *dev, const uint8_t *const report)
{
	K_SPINLOCK(&lock) {
		inflight = false;
	}
	k_work_submit(&tx_work);
}

static const struct hid_device_ops hid_ops = {
	.iface_ready = iface_ready_cb,
	.get_report = get_report_cb,
	.set_report = set_report_cb,
	.set_idle = set_idle_cb,
	.get_idle = get_idle_cb,
	.set_protocol = set_protocol_cb,
	.input_report_done = input_report_done_cb,
};

/* ---- USB device ---- */

static void msg_cb(struct usbd_context *const ctx, const struct usbd_msg *const msg)
{
	LOG_INF("USBD: %s", usbd_msg_type_string(msg->type));

	switch (msg->type) {
	case USBD_MSG_VBUS_READY:
		if (usbd_can_detect_vbus(ctx) && usbd_enable(ctx)) {
			LOG_ERR("Failed to enable USB");
		}
		break;
	case USBD_MSG_VBUS_REMOVED:
		if (usbd_can_detect_vbus(ctx) && usbd_disable(ctx)) {
			LOG_ERR("Failed to disable USB");
		}
		break;
	case USBD_MSG_SUSPEND:
		K_SPINLOCK(&lock) {
			suspended = true;
		}
		break;
	case USBD_MSG_RESUME:
		K_SPINLOCK(&lock) {
			suspended = false;
		}
		k_work_submit(&tx_work); /* flush whatever woke us */
		break;
	case USBD_MSG_RESET:
		K_SPINLOCK(&lock) {
			suspended = false;
			boot_protocol = false;
		}
		break;
	default:
		break;
	}
}

int usb_kbd_init(usb_kbd_leds_cb_t leds_changed)
{
	int err;

	leds_cb = leds_changed;

	hid_dev = DEVICE_DT_GET_ONE(zephyr_hid_device);
	if (!device_is_ready(hid_dev)) {
		LOG_ERR("HID device not ready");
		return -ENODEV;
	}

	err = hid_device_register(hid_dev, report_desc, sizeof(report_desc), &hid_ops);
	if (err) {
		LOG_ERR("HID register failed (%d)", err);
		return err;
	}

	err = usbd_add_descriptor(&bridge_usbd, &bridge_lang);
	err = err ?: usbd_add_descriptor(&bridge_usbd, &bridge_mfr);
	err = err ?: usbd_add_descriptor(&bridge_usbd, &bridge_product);
	err = err ?: usbd_add_descriptor(&bridge_usbd, &bridge_sn);
	err = err ?: usbd_add_configuration(&bridge_usbd, USBD_SPEED_FS, &bridge_fs_config);
	err = err ?: usbd_register_all_classes(&bridge_usbd, USBD_SPEED_FS, 1, NULL);
	if (err) {
		LOG_ERR("USB setup failed (%d)", err);
		return err;
	}

	if (IS_ENABLED(CONFIG_BRIDGE_USB_LOG)) {
		/* composite device with IAD (CDC ACM next to HID) */
		usbd_device_set_code_triple(&bridge_usbd, USBD_SPEED_FS,
					    USB_BCC_MISCELLANEOUS, 0x02, 0x01);
	} else {
		usbd_device_set_code_triple(&bridge_usbd, USBD_SPEED_FS, 0, 0, 0);
	}
	usbd_self_powered(&bridge_usbd, false);

	err = usbd_msg_register_cb(&bridge_usbd, msg_cb);
	err = err ?: usbd_init(&bridge_usbd);
	if (err) {
		LOG_ERR("USB init failed (%d)", err);
		return err;
	}

	if (!usbd_can_detect_vbus(&bridge_usbd)) {
		err = usbd_enable(&bridge_usbd);
		if (err) {
			LOG_ERR("USB enable failed (%d)", err);
			return err;
		}
	}

	return 0;
}
