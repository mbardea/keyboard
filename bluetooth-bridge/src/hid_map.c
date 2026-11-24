/* SPDX-License-Identifier: Apache-2.0 */
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include "hid_map.h"

#define PAGE_KEYBOARD 0x07
#define PAGE_CONSUMER 0x0C

#define MAX_REPORT_IDS 8

static uint32_t bits_get(const uint8_t *d, size_t len, uint32_t off, uint8_t n)
{
	uint32_t v = 0;

	for (uint8_t i = 0; i < n; i++) {
		uint32_t b = off + i;

		if ((b / 8) >= len) {
			break;
		}
		if (d[b / 8] & BIT(b % 8)) {
			v |= BIT(i);
		}
	}
	return v;
}

int hid_map_parse(const uint8_t *map, size_t len, struct hid_layout *out)
{
	struct {
		uint16_t page;
		uint8_t rid;
		uint8_t size;
		uint16_t count;
	} g = {0};
	struct {
		uint8_t id;
		uint16_t off;
	} offs[MAX_REPORT_IDS] = {0};
	uint8_t n_offs = 0;
	uint16_t umin = 0, ufirst = 0;
	bool have_min = false, have_first = false;
	size_t i = 0;

	memset(out, 0, sizeof(*out));

	while (i < len) {
		uint8_t prefix = map[i];
		uint32_t val = 0;
		size_t size;

		if (prefix == 0xFE) { /* long item: skip */
			if (i + 1 >= len) {
				break;
			}
			i += 3 + map[i + 1];
			continue;
		}

		size = prefix & 3;
		if (size == 3) {
			size = 4;
		}
		if (i + 1 + size > len) {
			break;
		}
		for (size_t k = 0; k < size; k++) {
			val |= (uint32_t)map[i + 1 + k] << (8 * k);
		}
		i += 1 + size;

		uint8_t type = (prefix >> 2) & 3;
		uint8_t tag = prefix >> 4;

		if (type == 1) { /* global */
			switch (tag) {
			case 0: g.page = val; break;
			case 7: g.size = val; break;
			case 8: g.rid = val; break;
			case 9: g.count = val; break;
			default: break;
			}
		} else if (type == 2) { /* local */
			switch (tag) {
			case 0:
				if (!have_first) {
					ufirst = val;
					have_first = true;
				}
				break;
			case 1:
				umin = val;
				have_min = true;
				break;
			default: break;
			}
		} else if (type == 0) { /* main */
			if (tag == 8) { /* Input */
				uint8_t k;

				for (k = 0; k < n_offs && offs[k].id != g.rid; k++) {
				}
				if (k == n_offs && n_offs < MAX_REPORT_IDS) {
					offs[n_offs++].id = g.rid;
				}
				if (k < MAX_REPORT_IDS) {
					bool is_const = val & 1;
					bool is_var = val & 2;

					if (!is_const && g.size >= 1 && g.size <= 16 &&
					    (g.page == PAGE_KEYBOARD || g.page == PAGE_CONSUMER) &&
					    out->n < HID_MAP_MAX_FIELDS) {
						struct hid_field *f = &out->f[out->n++];

						f->report_id = g.rid;
						f->array = !is_var;
						f->size = g.size;
						f->count = g.count;
						f->page = g.page;
						f->usage_min = have_min ? umin : ufirst;
						f->bit_off = offs[k].off;
					}
					offs[k].off += g.size * g.count;
				}
			}
			/* Locals do not survive a main item. */
			have_min = have_first = false;
			umin = ufirst = 0;
		}
	}

	for (uint8_t k = 0; k < out->n; k++) {
		if (out->f[k].page == PAGE_KEYBOARD) {
			return 0;
		}
	}
	return -ENOENT;
}

static struct hid_field *add_field(struct hid_layout *l, uint8_t id, bool array, uint8_t size,
				   uint16_t count, uint16_t page, uint16_t umin, uint16_t off)
{
	if (l->n >= HID_MAP_MAX_FIELDS) {
		return NULL;
	}

	struct hid_field *f = &l->f[l->n++];

	*f = (struct hid_field){
		.report_id = id, .array = array, .size = size, .count = count,
		.page = page, .usage_min = umin, .bit_off = off,
	};
	return f;
}

void hid_layout_default(struct hid_layout *out, size_t kbd_len, size_t cons_len)
{
	memset(out, 0, sizeof(*out));

	if (kbd_len >= 2) {
		add_field(out, 1, false, 1, 8, PAGE_KEYBOARD, 0xE0, 0);
		if (kbd_len == 8) { /* HKRO: 6 key array */
			add_field(out, 1, true, 8, 6, PAGE_KEYBOARD, 0, 16);
		} else if (kbd_len > 2) { /* NKRO: bitmap, bit n = usage n */
			add_field(out, 1, false, 1, (kbd_len - 2) * 8, PAGE_KEYBOARD, 0, 16);
		}
	}
	if (cons_len == 12) {
		add_field(out, 2, true, 16, 6, PAGE_CONSUMER, 0, 0);
	} else if (cons_len > 0) {
		add_field(out, 2, true, 8, cons_len, PAGE_CONSUMER, 0, 0);
	}
}

static void add_key(struct kbd_state *st, uint16_t usage)
{
	if (usage >= 0xE0 && usage <= 0xE7) {
		st->mods |= BIT(usage - 0xE0);
	} else if (usage >= 4 && usage <= BRIDGE_KEY_MAX_USAGE) {
		st->keys[usage / 8] |= BIT(usage % 8);
	}
}

static void add_consumer(struct kbd_state *st, uint16_t usage)
{
	if (usage == 0 || usage > BRIDGE_CONSUMER_MAX) {
		return;
	}
	for (int i = 0; i < BRIDGE_CONSUMER_SLOTS; i++) {
		if (st->consumer[i] == usage) {
			return;
		}
	}
	for (int i = 0; i < BRIDGE_CONSUMER_SLOTS; i++) {
		if (st->consumer[i] == 0) {
			st->consumer[i] = usage;
			return;
		}
	}
}

bool hid_layout_decode(const struct hid_layout *l, uint8_t report_id,
		       const uint8_t *data, size_t len, struct kbd_state *st)
{
	struct kbd_state old = *st;
	bool kbd_cleared = false, cons_cleared = false;

	for (uint8_t k = 0; k < l->n; k++) {
		const struct hid_field *f = &l->f[k];

		if (f->report_id != report_id) {
			continue;
		}
		if (f->page == PAGE_KEYBOARD && !kbd_cleared) {
			st->mods = 0;
			memset(st->keys, 0, sizeof(st->keys));
			kbd_cleared = true;
		}
		if (f->page == PAGE_CONSUMER && !cons_cleared) {
			memset(st->consumer, 0, sizeof(st->consumer));
			cons_cleared = true;
		}

		for (uint16_t e = 0; e < f->count; e++) {
			uint32_t v = bits_get(data, len, f->bit_off + (uint32_t)e * f->size, f->size);

			if (f->array) {
				if (v == 0) {
					continue;
				}
				if (f->page == PAGE_KEYBOARD) {
					add_key(st, v);
				} else {
					add_consumer(st, v);
				}
			} else if (v) {
				uint16_t usage = f->usage_min + e;

				if (f->page == PAGE_KEYBOARD) {
					add_key(st, usage);
				} else {
					add_consumer(st, usage);
				}
			}
		}
	}

	return memcmp(&old, st, sizeof(old)) != 0;
}
