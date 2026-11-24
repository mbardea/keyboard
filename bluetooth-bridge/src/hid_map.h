/* SPDX-License-Identifier: Apache-2.0 */
#ifndef HID_MAP_H_
#define HID_MAP_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "bridge.h"

/*
 * Minimal HID report map reader: keeps only the Input fields on the Keyboard
 * (0x07) and Consumer (0x0C) usage pages, which is all the bridge forwards.
 * With the layout a notification can be decoded without assuming ZMK's formats.
 */

#define HID_MAP_MAX_FIELDS 8

struct hid_field {
	uint8_t report_id;
	bool array;          /* array of usage codes, otherwise one bit/value per usage */
	uint8_t size;        /* bits per element (1..16) */
	uint16_t count;
	uint16_t page;
	uint16_t usage_min;  /* variable fields: usage of element 0 */
	uint16_t bit_off;    /* offset in the report body (report ID not included) */
};

struct hid_layout {
	uint8_t n;
	struct hid_field f[HID_MAP_MAX_FIELDS];
};

/* Returns 0 if at least one keyboard field was found. */
int hid_map_parse(const uint8_t *map, size_t len, struct hid_layout *out);

/*
 * Fallback when the report map cannot be read: the ZMK defaults.
 * kbd_len/cons_len are the sizes of input reports 1 and 2 (0 if absent).
 */
void hid_layout_default(struct hid_layout *out, size_t kbd_len, size_t cons_len);

/* Decode one input report into @p st. Returns true if the state changed. */
bool hid_layout_decode(const struct hid_layout *l, uint8_t report_id,
		       const uint8_t *data, size_t len, struct kbd_state *st);

#endif /* HID_MAP_H_ */
