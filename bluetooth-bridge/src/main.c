/* SPDX-License-Identifier: Apache-2.0 */
/*
 * BLE keyboard bridge: BLE central that keeps up to BRIDGE_MAX_KEYBOARDS
 * keyboards connected (BRIDGE_MAX_BONDS saved) and merges their key presses
 * into one USB HID keyboard.
 *
 * Locking: `lock` (spinlock) protects slot state and the pairing/message
 * state; `merge_mtx` serialises merge + publish so an older merge can never
 * overtake a newer one (that would leave a key stuck on the PC).
 * Never return/break inside a K_SPINLOCK block.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/input/input.h>
#include <zephyr/settings/settings.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/bluetooth/gatt.h>
#include <bluetooth/gatt_dm.h>
#include <bluetooth/services/hogp.h>
#include <zephyr/logging/log.h>

#include "bridge.h"
#include "hid_map.h"

LOG_MODULE_REGISTER(bridge, LOG_LEVEL_INF);

#define FLASH_MS        200
#define MSG_MS          3000
#define LONG_PRESS_S    5
#define UI_PERIOD_MS    100
#define MAP_BUF_SIZE    512

enum slot_state {
	SLOT_FREE,
	SLOT_CONNECTING,  /* connection attempt pending */
	SLOT_ENCRYPTING,  /* connected, waiting for security */
	SLOT_DISCOVERING, /* GATT discovery of HIDS */
	SLOT_SETUP,       /* HoG client ready, reading map / subscribing */
	SLOT_READY,
};

struct slot {
	struct bt_conn *conn;
	bt_addr_le_t addr;
	enum slot_state state;
	bool pairing;     /* connected as a new keyboard in pairing mode */
	bool muted;

	struct bt_hogp hogp;
	struct hid_layout layout;
	bool layout_valid;
	struct kbd_state st;
	int64_t flash_until;

	struct k_work ready_work;
	struct k_work sub_work;
};

static struct slot slots[BRIDGE_MAX_KEYBOARDS];

static struct k_spinlock lock;
static K_MUTEX_DEFINE(merge_mtx);

/* Report map read: one at a time, shared buffer. */
static K_SEM_DEFINE(map_sem, 1, 1);
static uint8_t map_buf[MAP_BUF_SIZE];
static size_t map_len;
static struct slot *map_owner;

/* Bonded keyboards (identity addresses), mirrored from the stack. */
static bt_addr_le_t bonds[BRIDGE_MAX_BONDS];
static uint8_t n_bonds;

static struct {
	bool active;
	int64_t deadline;
	int8_t rssi;
	int64_t rssi_time;
	bool passkey_valid;
	uint32_t passkey;
} pairing;

static struct {
	char line[2][13];
	int64_t until;
} message;

static struct k_work_delayable ui_work;
static struct k_work_delayable pair_timeout_work;
static struct k_work_delayable forget_work;
static struct k_work pair_toggle_work;
static struct k_work leds_work;
static struct k_work scan_work;
static atomic_t leds_value;
static bool forget_fired;

static void scan_start(void);
static void merge_publish(void);

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static void show_message(const char *l1, const char *l2)
{
	K_SPINLOCK(&lock) {
		snprintf(message.line[0], sizeof(message.line[0]), "%s", l1);
		snprintf(message.line[1], sizeof(message.line[1]), "%s", l2);
		message.until = k_uptime_get() + MSG_MS;
	}
}

static struct slot *slot_by_conn(const struct bt_conn *conn)
{
	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		if (slots[i].conn == conn && conn != NULL) {
			return &slots[i];
		}
	}
	return NULL;
}

static struct slot *slot_by_addr(const bt_addr_le_t *addr)
{
	struct slot *found = NULL;

	K_SPINLOCK(&lock) {
		for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
			if (slots[i].state != SLOT_FREE && bt_addr_le_eq(&slots[i].addr, addr)) {
				found = &slots[i];
			}
		}
	}
	return found;
}

static int slots_in_use(void)
{
	int n = 0;

	K_SPINLOCK(&lock) {
		for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
			if (slots[i].state != SLOT_FREE) {
				n++;
			}
		}
	}
	return n;
}

static bool connect_pending(void)
{
	bool pending = false;

	K_SPINLOCK(&lock) {
		for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
			if (slots[i].state == SLOT_CONNECTING) {
				pending = true;
			}
		}
	}
	return pending;
}

/* ------------------------------------------------------------------ */
/* bond cache                                                          */
/* ------------------------------------------------------------------ */

static void bond_collect(const struct bt_bond_info *info, void *user_data)
{
	if (n_bonds < ARRAY_SIZE(bonds)) {
		bonds[n_bonds++] = info->addr;
	}
}

static void bonds_refresh(void)
{
	K_SPINLOCK(&lock) {
		n_bonds = 0;
		bt_foreach_bond(BT_ID_DEFAULT, bond_collect, NULL);
	}
	LOG_INF("%u bonded keyboard(s)", n_bonds);
}

static bool bond_known(const bt_addr_le_t *addr)
{
	bool known = false;

	K_SPINLOCK(&lock) {
		for (uint8_t i = 0; i < n_bonds; i++) {
			if (bt_addr_le_eq(&bonds[i], addr)) {
				known = true;
			}
		}
	}
	return known;
}

/* ------------------------------------------------------------------ */
/* merge                                                               */
/* ------------------------------------------------------------------ */

static void merge_add_consumer(struct kbd_state *m, uint16_t usage)
{
	for (int i = 0; i < BRIDGE_CONSUMER_SLOTS; i++) {
		if (m->consumer[i] == usage) {
			return;
		}
	}
	for (int i = 0; i < BRIDGE_CONSUMER_SLOTS; i++) {
		if (m->consumer[i] == 0) {
			m->consumer[i] = usage;
			return;
		}
	}
}

static void merge_publish(void)
{
	struct kbd_state merged = {0};

	k_mutex_lock(&merge_mtx, K_FOREVER);

	K_SPINLOCK(&lock) {
		for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
			const struct slot *s = &slots[i];

			if (s->state != SLOT_READY || s->muted) {
				continue;
			}
			merged.mods |= s->st.mods;
			for (int k = 0; k < BRIDGE_KEY_BITMAP_LEN; k++) {
				merged.keys[k] |= s->st.keys[k];
			}
			for (int c = 0; c < BRIDGE_CONSUMER_SLOTS; c++) {
				if (s->st.consumer[c]) {
					merge_add_consumer(&merged, s->st.consumer[c]);
				}
			}
		}
	}

	usb_kbd_publish(&merged);

	k_mutex_unlock(&merge_mtx);
}

/* ------------------------------------------------------------------ */
/* HoG client                                                          */
/* ------------------------------------------------------------------ */

static uint8_t notify_cb(struct bt_hogp *hogp, struct bt_hogp_rep_info *rep, uint8_t err,
			 const uint8_t *data)
{
	struct slot *s = CONTAINER_OF(hogp, struct slot, hogp);
	bool changed = false;

	if (!data) {
		return BT_GATT_ITER_STOP;
	}

	uint8_t id = bt_hogp_rep_id(rep);
	size_t len = bt_hogp_rep_size(rep);

	LOG_HEXDUMP_DBG(data, len, "input report");

	K_SPINLOCK(&lock) {
		if (s->state == SLOT_READY) {
			changed = hid_layout_decode(&s->layout, id, data, len, &s->st);
			if (changed) {
				s->flash_until = k_uptime_get() + FLASH_MS;
			}
		}
	}

	if (changed) {
		merge_publish();
	}
	return BT_GATT_ITER_CONTINUE;
}

static void send_leds(struct slot *s)
{
	uint8_t val = atomic_get(&leds_value);
	struct bt_hogp_rep_info *rep = bt_hogp_rep_find(&s->hogp, BT_HIDS_REPORT_TYPE_OUTPUT, 1);

	if (!rep) {
		return;
	}

	int err = bt_hogp_rep_write_wo_rsp(&s->hogp, rep, &val, sizeof(val), NULL);

	if (err) {
		LOG_WRN("LED write failed (%d)", err);
	}
}

static void leds_work_fn(struct k_work *work)
{
	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		if (slots[i].state == SLOT_READY) {
			send_leds(&slots[i]);
		}
	}
}

static void leds_changed(uint8_t leds)
{
	atomic_set(&leds_value, leds);
	k_work_submit(&leds_work);
}

static void layout_default_from_reps(struct slot *s, struct hid_layout *out)
{
	size_t kbd_len = 0, cons_len = 0;
	struct bt_hogp_rep_info *rep = NULL;

	while ((rep = bt_hogp_rep_next(&s->hogp, rep)) != NULL) {
		if (bt_hogp_rep_type(rep) != BT_HIDS_REPORT_TYPE_INPUT) {
			continue;
		}
		LOG_INF("input report id %u size %zu", bt_hogp_rep_id(rep), bt_hogp_rep_size(rep));
		if (bt_hogp_rep_id(rep) == 1) {
			kbd_len = bt_hogp_rep_size(rep);
		} else if (bt_hogp_rep_id(rep) == 2) {
			cons_len = bt_hogp_rep_size(rep);
		}
	}
	hid_layout_default(out, kbd_len, cons_len);
}

static void sub_work_fn(struct k_work *work)
{
	struct slot *s = CONTAINER_OF(work, struct slot, sub_work);
	struct bt_hogp_rep_info *rep = NULL;
	struct hid_layout layout;
	bool valid;

	if (s->conn == NULL || s->state != SLOT_SETUP) {
		return;
	}

	K_SPINLOCK(&lock) {
		layout = s->layout;
		valid = s->layout_valid;
	}
	if (!valid) {
		LOG_WRN("No usable report map, assuming ZMK defaults");
		layout_default_from_reps(s, &layout);
		K_SPINLOCK(&lock) {
			s->layout = layout;
			s->layout_valid = true;
		}
	}

	for (uint8_t i = 0; i < layout.n; i++) {
		const struct hid_field *f = &layout.f[i];

		LOG_INF("field: id %u page 0x%02x %s size %u count %u off %u umin 0x%x", f->report_id,
			f->page, f->array ? "array" : "var", f->size, f->count, f->bit_off,
			f->usage_min);
	}

	while ((rep = bt_hogp_rep_next(&s->hogp, rep)) != NULL) {
		bool used = false;

		if (bt_hogp_rep_type(rep) != BT_HIDS_REPORT_TYPE_INPUT) {
			continue;
		}
		for (uint8_t i = 0; i < layout.n; i++) {
			if (layout.f[i].report_id == bt_hogp_rep_id(rep)) {
				used = true;
			}
		}
		if (!used) {
			continue;
		}

		int err = bt_hogp_rep_subscribe(&s->hogp, rep, notify_cb);

		LOG_INF("subscribe report id %u size %zu: %d", bt_hogp_rep_id(rep),
			bt_hogp_rep_size(rep), err);
	}

	K_SPINLOCK(&lock) {
		s->state = SLOT_READY;
	}
	send_leds(s);
	LOG_INF("keyboard ready");
}

static void map_finish(struct slot *s)
{
	struct hid_layout layout;
	bool ok = false;

	if (map_len > 0) {
		LOG_HEXDUMP_INF(map_buf, map_len, "report map");
		ok = hid_map_parse(map_buf, map_len, &layout) == 0;
	}

	K_SPINLOCK(&lock) {
		if (ok) {
			s->layout = layout;
		}
		s->layout_valid = ok;
	}

	map_owner = NULL;
	k_sem_give(&map_sem);
	k_work_submit(&s->sub_work);
}

static void map_cb(struct bt_hogp *hogp, uint8_t err, const uint8_t *data, size_t size,
		   size_t offset)
{
	struct slot *s = CONTAINER_OF(hogp, struct slot, hogp);

	if (map_owner != s) {
		return; /* stale: slot was released meanwhile */
	}

	if (!err && data && size > 0 && map_len + size <= sizeof(map_buf)) {
		memcpy(&map_buf[map_len], data, size);
		map_len += size;
		/* The map may span several reads; an empty or failed read ends it. */
		if (bt_hogp_map_read(hogp, map_cb, map_len, K_NO_WAIT) == 0) {
			return;
		}
	}

	map_finish(s);
}

static void ready_work_fn(struct k_work *work)
{
	struct slot *s = CONTAINER_OF(work, struct slot, ready_work);

	if (s->conn == NULL) {
		return;
	}

	K_SPINLOCK(&lock) {
		s->state = SLOT_SETUP;
	}

	if (k_sem_take(&map_sem, K_SECONDS(3)) != 0) {
		LOG_WRN("Report map reader busy");
		s->layout_valid = false;
		k_work_submit(&s->sub_work);
		return;
	}

	map_owner = s;
	map_len = 0;
	int err = bt_hogp_map_read(&s->hogp, map_cb, 0, K_SECONDS(1));

	if (err) {
		LOG_WRN("Report map read failed (%d)", err);
		map_finish(s);
	}
}

static void hogp_ready_cb(struct bt_hogp *hogp)
{
	struct slot *s = CONTAINER_OF(hogp, struct slot, hogp);

	k_work_submit(&s->ready_work);
}

static void hogp_prep_fail_cb(struct bt_hogp *hogp, int err)
{
	struct slot *s = CONTAINER_OF(hogp, struct slot, hogp);

	LOG_ERR("HoG preparation failed (%d)", err);
	if (s->conn) {
		bt_conn_disconnect(s->conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
}

static void hogp_pm_update_cb(struct bt_hogp *hogp)
{
	LOG_INF("protocol mode: %s", bt_hogp_pm_get(hogp) == BT_HIDS_PM_BOOT ? "boot" : "report");
}

static const struct bt_hogp_init_params hogp_params = {
	.ready_cb = hogp_ready_cb,
	.prep_error_cb = hogp_prep_fail_cb,
	.pm_update_cb = hogp_pm_update_cb,
};

/* ------------------------------------------------------------------ */
/* GATT discovery                                                      */
/* ------------------------------------------------------------------ */

static void dm_completed(struct bt_gatt_dm *dm, void *context)
{
	struct slot *s = context;
	int err = bt_hogp_handles_assign(dm, &s->hogp);

	if (err) {
		LOG_ERR("HoG handles assign failed (%d)", err);
		bt_conn_disconnect(s->conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
	bt_gatt_dm_data_release(dm);
}

static void dm_not_found(struct bt_conn *conn, void *context)
{
	LOG_WRN("HIDS not found, dropping");
	bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static void dm_error(struct bt_conn *conn, int err, void *context)
{
	LOG_WRN("Discovery failed (%d)", err);
	bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static const struct bt_gatt_dm_cb dm_cb = {
	.completed = dm_completed,
	.service_not_found = dm_not_found,
	.error_found = dm_error,
};

/* ------------------------------------------------------------------ */
/* connection callbacks                                                */
/* ------------------------------------------------------------------ */

static void slot_release(struct slot *s)
{
	(void)k_work_cancel(&s->ready_work);
	(void)k_work_cancel(&s->sub_work);

	if (map_owner == s) {
		map_owner = NULL;
		k_sem_give(&map_sem);
	}
	if (bt_hogp_assign_check(&s->hogp)) {
		bt_hogp_release(&s->hogp);
	}

	struct bt_conn *conn = s->conn;

	K_SPINLOCK(&lock) {
		memset(&s->st, 0, sizeof(s->st));
		s->layout_valid = false;
		s->state = SLOT_FREE;
		s->conn = NULL;
		s->pairing = false;
	}
	if (conn) {
		bt_conn_unref(conn);
	}
}

static void connected(struct bt_conn *conn, uint8_t conn_err)
{
	struct slot *s = slot_by_conn(conn);
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));

	if (!s) {
		return;
	}

	if (conn_err) {
		LOG_WRN("Connect to %s failed: 0x%02x %s", addr, conn_err,
			bt_hci_err_to_str(conn_err));
		slot_release(s);
		scan_start();
		return;
	}

	LOG_INF("Connected %s", addr);
	K_SPINLOCK(&lock) {
		s->state = SLOT_ENCRYPTING;
	}

	int err = bt_conn_set_security(conn, BT_SECURITY_L2);

	if (err) {
		LOG_ERR("Security request failed (%d)", err);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}

	scan_start(); /* other keyboards may still be waking up */
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	struct slot *s = slot_by_conn(conn);
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("Disconnected %s: 0x%02x %s", addr, reason, bt_hci_err_to_str(reason));

	if (!s) {
		return;
	}

	slot_release(s);
	merge_publish(); /* release whatever keys this keyboard was holding */
	scan_start();
}

static void security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
	struct slot *s = slot_by_conn(conn);

	if (!s) {
		return;
	}

	if (err) {
		LOG_WRN("Security failed: level %u err %d %s", level, err, bt_security_err_to_str(err));

		if (err == BT_SECURITY_ERR_PIN_OR_KEY_MISSING && !s->pairing) {
			/* Keyboard no longer knows us (bond cleared there): drop the stale bond. */
			bt_unpair(BT_ID_DEFAULT, bt_conn_get_dst(conn));
			bonds_refresh();
			show_message("RE-PAIR", "NEEDED");
		}
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		return;
	}

	if (level < BT_SECURITY_L2 || s->state != SLOT_ENCRYPTING) {
		return;
	}

	LOG_INF("Security level %u", level);
	K_SPINLOCK(&lock) {
		s->state = SLOT_DISCOVERING;
	}

	int ret = bt_gatt_dm_start(conn, BT_UUID_HIDS, &dm_cb, s);

	if (ret) {
		LOG_ERR("Discovery start failed (%d)", ret);
		bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	}
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
	.security_changed = security_changed,
};

/* ------------------------------------------------------------------ */
/* pairing                                                             */
/* ------------------------------------------------------------------ */

static void pairing_stop(const char *l1, const char *l2)
{
	K_SPINLOCK(&lock) {
		pairing.active = false;
		pairing.passkey_valid = false;
	}
	(void)k_work_cancel_delayable(&pair_timeout_work);
	if (l1) {
		show_message(l1, l2);
	}
}

static void pair_timeout_fn(struct k_work *work)
{
	bool expired;

	K_SPINLOCK(&lock) {
		expired = pairing.active && k_uptime_get() >= pairing.deadline;
	}

	if (expired) {
		pairing_stop("PAIRING", "TIMED OUT");
	} else if (pairing.active) {
		k_work_reschedule(&pair_timeout_work, K_MSEC(500));
	}
}

static void pairing_start(void)
{
	if (n_bonds >= BRIDGE_MAX_BONDS) {
		show_message("LIST FULL", "HOLD=FORGET");
		return;
	}
	if (slots_in_use() >= BRIDGE_MAX_KEYBOARDS) {
		show_message("NO FREE SLOT", "");
		return;
	}

	K_SPINLOCK(&lock) {
		pairing.active = true;
		pairing.deadline = k_uptime_get() + CONFIG_BRIDGE_PAIR_TIMEOUT_S * 1000LL;
		pairing.rssi = 0;
		pairing.passkey_valid = false;
	}
	k_work_reschedule(&pair_timeout_work, K_MSEC(500));
	LOG_INF("Pairing mode on");
	scan_start();
}

static void pair_toggle_fn(struct k_work *work)
{
	if (pairing.active) {
		pairing_stop("PAIRING", "CANCELLED");
	} else {
		pairing_start();
	}
}

static void auth_passkey_display(struct bt_conn *conn, unsigned int passkey)
{
	LOG_INF("Passkey: %06u", passkey);
	K_SPINLOCK(&lock) {
		pairing.passkey = passkey;
		pairing.passkey_valid = true;
	}
}

static void auth_cancel(struct bt_conn *conn)
{
	LOG_INF("Pairing cancelled");
	K_SPINLOCK(&lock) {
		pairing.passkey_valid = false;
	}
}

static const struct bt_conn_auth_cb auth_cb = {
	.passkey_display = auth_passkey_display,
	.cancel = auth_cancel,
};

static void pairing_complete(struct bt_conn *conn, bool bonded)
{
	struct slot *s = slot_by_conn(conn);

	LOG_INF("Pairing complete, bonded %d", bonded);
	bonds_refresh();

	if (s && s->pairing && pairing.active) {
		char l2[13];

		snprintf(l2, sizeof(l2), "%u/%u SAVED", n_bonds, BRIDGE_MAX_BONDS);
		pairing_stop("ADDED", l2);
	}
}

static void pairing_failed(struct bt_conn *conn, enum bt_security_err reason)
{
	struct slot *s = slot_by_conn(conn);

	LOG_WRN("Pairing failed: %d %s", reason, bt_security_err_to_str(reason));
	if (s && s->pairing) {
		K_SPINLOCK(&lock) {
			pairing.passkey_valid = false;
		}
		show_message("PAIR FAILED", "TRY AGAIN");
	}
}

static void bond_deleted(uint8_t id, const bt_addr_le_t *peer)
{
	bonds_refresh();
}

static struct bt_conn_auth_info_cb auth_info_cb = {
	.pairing_complete = pairing_complete,
	.pairing_failed = pairing_failed,
	.bond_deleted = bond_deleted,
};

/* ------------------------------------------------------------------ */
/* scanning                                                            */
/* ------------------------------------------------------------------ */

static const struct bt_le_conn_param conn_param = BT_LE_CONN_PARAM_INIT(12, 24, 0, 400);

static bool ad_has_hids(struct bt_data *data, void *user_data)
{
	bool *found = user_data;

	if (data->type == BT_DATA_UUID16_ALL || data->type == BT_DATA_UUID16_SOME) {
		for (size_t i = 0; i + 1 < data->data_len; i += 2) {
			if (sys_get_le16(&data->data[i]) == BT_UUID_HIDS_VAL) {
				*found = true;
				return false;
			}
		}
	}
	return true;
}

static void connect_to(const bt_addr_le_t *addr, bool for_pairing)
{
	struct slot *s = NULL;
	struct bt_conn *conn = NULL;

	K_SPINLOCK(&lock) {
		for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
			if (slots[i].state == SLOT_FREE && s == NULL) {
				s = &slots[i];
				s->state = SLOT_CONNECTING; /* reserve */
				s->addr = *addr;
				s->pairing = for_pairing;
			}
		}
	}
	if (!s) {
		return;
	}

	(void)bt_le_scan_stop();

	int err = bt_conn_le_create(addr, BT_CONN_LE_CREATE_CONN, &conn_param, &conn);

	if (err) {
		LOG_WRN("Connection create failed (%d)", err);
		K_SPINLOCK(&lock) {
			s->state = SLOT_FREE;
			s->pairing = false;
		}
		scan_start();
		return;
	}
	s->conn = conn; /* keeps the reference from bt_conn_le_create() */
}

static void scan_recv(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
		      struct net_buf_simple *ad)
{
	if (type != BT_GAP_ADV_TYPE_ADV_IND && type != BT_GAP_ADV_TYPE_ADV_DIRECT_IND) {
		return;
	}
	if (connect_pending() || slots_in_use() >= BRIDGE_MAX_KEYBOARDS || slot_by_addr(addr)) {
		return;
	}

	if (bond_known(addr)) {
		LOG_INF("Bonded keyboard seen (rssi %d, type %u)", rssi, type);
		connect_to(addr, false);
		return;
	}

	/* Unknown keyboard: only while pairing, only HIDS, only when close. */
	if (!pairing.active) {
		return;
	}

	bool hids = false;

	bt_data_parse(ad, ad_has_hids, &hids);
	if (!hids) {
		return;
	}

	K_SPINLOCK(&lock) {
		pairing.rssi = rssi;
		pairing.rssi_time = k_uptime_get();
	}
	if (rssi < CONFIG_BRIDGE_PAIR_MIN_RSSI) {
		return;
	}
	if (n_bonds >= BRIDGE_MAX_BONDS) {
		pairing_stop("LIST FULL", "HOLD=FORGET");
		return;
	}

	LOG_INF("Pairing with keyboard (rssi %d)", rssi);
	connect_to(addr, true);
}

static void scan_work_fn(struct k_work *work)
{
	static const struct bt_le_scan_param param = {
		.type = BT_LE_SCAN_TYPE_PASSIVE,
		.options = BT_LE_SCAN_OPT_NONE,
		.interval = BT_GAP_SCAN_FAST_INTERVAL,
		.window = BT_GAP_SCAN_FAST_WINDOW,
	};

	if (slots_in_use() >= BRIDGE_MAX_KEYBOARDS || connect_pending()) {
		return;
	}

	int err = bt_le_scan_start(&param, scan_recv);

	if (err && err != -EALREADY) {
		LOG_ERR("Scan start failed (%d)", err);
	}
}

/* Callable from BT callbacks and other contexts. */
static void scan_start(void)
{
	k_work_submit(&scan_work);
}

/* ------------------------------------------------------------------ */
/* button                                                              */
/* ------------------------------------------------------------------ */

static void forget_all_fn(struct k_work *work)
{
	forget_fired = true;
	LOG_WRN("Forget all keyboards");
	pairing_stop(NULL, NULL);

	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		if (slots[i].conn) {
			bt_conn_disconnect(slots[i].conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
		}
	}
	bt_unpair(BT_ID_DEFAULT, NULL);
	bonds_refresh();
	show_message("ALL KEYBOARDS", "FORGOTTEN");
}

static void button_cb(struct input_event *evt, void *user_data)
{
	if (evt->code != INPUT_KEY_0) {
		return;
	}

	if (evt->value) {
		forget_fired = false;
		k_work_reschedule(&forget_work, K_SECONDS(LONG_PRESS_S));
	} else {
		(void)k_work_cancel_delayable(&forget_work);
		if (!forget_fired) {
			k_work_submit(&pair_toggle_work);
		}
	}
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(buttons)), button_cb, NULL);

/* ------------------------------------------------------------------ */
/* UI model                                                            */
/* ------------------------------------------------------------------ */

static void ui_work_fn(struct k_work *work)
{
	static struct ui_model m;
	int64_t now = k_uptime_get();

	memset(&m, 0, sizeof(m));
	usb_kbd_get_status(&m.usb);
	m.leds = usb_kbd_get_leds();

	K_SPINLOCK(&lock) {
		m.bonds = n_bonds;

		for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
			const struct slot *s = &slots[i];
			struct ui_kbd *k = &m.kbd[i];

			if (s->state == SLOT_FREE) {
				continue;
			}
			k->state = s->state == SLOT_READY ? UI_KBD_CONNECTED : UI_KBD_CONNECTING;
			k->muted = s->muted;
			k->flash = now < s->flash_until;
			k->addr_tail[0] = s->addr.a.val[2];
			k->addr_tail[1] = s->addr.a.val[1];
			k->addr_tail[2] = s->addr.a.val[0];
		}

		if (now < message.until) {
			m.screen = UI_MESSAGE;
			snprintf(m.msg[0], sizeof(m.msg[0]), "%s", message.line[0]);
			snprintf(m.msg[1], sizeof(m.msg[1]), "%s", message.line[1]);
		} else if (pairing.active) {
			m.screen = UI_PAIRING;
			m.seconds_left = MAX(0, (pairing.deadline - now + 999) / 1000);
			m.passkey_valid = pairing.passkey_valid;
			m.passkey = pairing.passkey;
			m.rssi = (now - pairing.rssi_time < 3000) ? pairing.rssi : 0;
		} else {
			m.screen = UI_HOME;
		}
	}

	ui_update(&m);
	k_work_reschedule(&ui_work, K_MSEC(UI_PERIOD_MS));
}

/* ------------------------------------------------------------------ */

int main(void)
{
	int err;

	LOG_INF("BLE keyboard bridge starting");

	k_work_init_delayable(&ui_work, ui_work_fn);
	k_work_init_delayable(&pair_timeout_work, pair_timeout_fn);
	k_work_init_delayable(&forget_work, forget_all_fn);
	k_work_init(&pair_toggle_work, pair_toggle_fn);
	k_work_init(&leds_work, leds_work_fn);
	k_work_init(&scan_work, scan_work_fn);

	for (size_t i = 0; i < ARRAY_SIZE(slots); i++) {
		bt_hogp_init(&slots[i].hogp, &hogp_params);
		k_work_init(&slots[i].ready_work, ready_work_fn);
		k_work_init(&slots[i].sub_work, sub_work_fn);
	}

	err = ui_init();
	if (err) {
		LOG_ERR("UI init failed (%d), continuing without display", err);
	}

	err = usb_kbd_init(leds_changed);
	if (err) {
		LOG_ERR("USB init failed (%d)", err);
	}

	err = bt_conn_auth_cb_register(&auth_cb);
	err = err ?: bt_conn_auth_info_cb_register(&auth_info_cb);
	if (err) {
		LOG_ERR("Auth callbacks failed (%d)", err);
		return err;
	}

	err = bt_enable(NULL);
	if (err) {
		LOG_ERR("Bluetooth init failed (%d)", err);
		return err;
	}
	settings_load();
	bonds_refresh();

	k_work_reschedule(&ui_work, K_NO_WAIT);
	scan_start();

	LOG_INF("Ready");
	return 0;
}
