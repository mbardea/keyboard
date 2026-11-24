/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BRIDGE_H_
#define BRIDGE_H_

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/bluetooth/addr.h>

#define BRIDGE_MAX_KEYBOARDS CONFIG_BRIDGE_MAX_KEYBOARDS
#define BRIDGE_MAX_BONDS     CONFIG_BRIDGE_MAX_BONDS

/* Keyboard usages 0x00..0xA7 as a bitmap (modifiers E0..E7 are a separate byte). */
#define BRIDGE_KEY_MAX_USAGE   0xA7
#define BRIDGE_KEY_BITMAP_LEN  ((BRIDGE_KEY_MAX_USAGE + 1) / 8)
/* Consumer usages reported to the PC at once. */
#define BRIDGE_CONSUMER_SLOTS  4
#define BRIDGE_CONSUMER_MAX    0x3FF

/* Keys held on one keyboard, or the merge of all keyboards. */
struct kbd_state {
	uint8_t mods;
	uint8_t keys[BRIDGE_KEY_BITMAP_LEN];
	uint16_t consumer[BRIDGE_CONSUMER_SLOTS];
};

/* USB HID LED bits (output report). */
#define BRIDGE_LED_NUM    BIT(0)
#define BRIDGE_LED_CAPS   BIT(1)
#define BRIDGE_LED_SCROLL BIT(2)

/* ---- usb_kbd.c ---- */

struct usb_kbd_status {
	bool configured; /* HID interface active */
	bool suspended;
	bool boot_protocol;
};

typedef void (*usb_kbd_leds_cb_t)(uint8_t leds);

int usb_kbd_init(usb_kbd_leds_cb_t leds_cb);
/* Publish the merged state. Safe from any thread; never blocks. */
void usb_kbd_publish(const struct kbd_state *merged);
void usb_kbd_get_status(struct usb_kbd_status *st);
uint8_t usb_kbd_get_leds(void);

/* ---- ui.c ---- */

enum ui_screen {
	UI_HOME,
	UI_PAIRING,
	UI_MESSAGE,
};

enum ui_kbd_state {
	UI_KBD_NONE,
	UI_KBD_CONNECTING,
	UI_KBD_CONNECTED,
};

struct ui_kbd {
	enum ui_kbd_state state;
	bool muted;
	bool flash; /* a key was pressed in the last ~200 ms */
	uint8_t addr_tail[3];
};

struct ui_model {
	enum ui_screen screen;
	struct usb_kbd_status usb;
	uint8_t leds;
	uint8_t bonds;
	struct ui_kbd kbd[BRIDGE_MAX_KEYBOARDS];

	/* UI_PAIRING */
	int8_t rssi;       /* 0 = nothing heard yet */
	uint16_t seconds_left;
	bool passkey_valid;
	uint32_t passkey;

	/* UI_MESSAGE: two lines of up to 12 characters */
	char msg[2][13];
};

int ui_init(void);
void ui_update(const struct ui_model *model);

#endif /* BRIDGE_H_ */
