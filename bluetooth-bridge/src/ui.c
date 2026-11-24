/* SPDX-License-Identifier: Apache-2.0 */
/*
 * OLED output with the character framebuffer. The default 10x16 font gives
 * 12 columns x 4 rows on a 128x64 panel. The model is copied in by ui_update()
 * and drawn from the UI thread, so callers never wait for the I2C bus.
 */
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/display/cfb.h>
#include <zephyr/logging/log.h>

#include "bridge.h"

LOG_MODULE_REGISTER(ui, LOG_LEVEL_INF);

#define UI_COLS 12
#define UI_ROWS 4
#define UI_REFRESH_MS 100

struct row {
	char text[UI_COLS + 1];
	bool invert;
};

static const struct device *const disp = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static uint8_t font_w, font_h;

static struct ui_model model;
static K_MUTEX_DEFINE(model_lock);
static K_SEM_DEFINE(redraw, 0, 1);

static void put(struct row *r, const char *fmt, ...) __printf_like(2, 3);

static void put(struct row *r, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(r->text, sizeof(r->text), fmt, ap);
	va_end(ap);
}

static void build_home(const struct ui_model *m, struct row rows[UI_ROWS])
{
	const char *usb = !m->usb.configured ? "---" : m->usb.suspended ? "SLP" : "USB";
	unsigned int shown = 0, connected = 0;

	put(&rows[0], "%s %c%c%c %u/%u", usb,
	    (m->leds & BRIDGE_LED_CAPS) ? 'C' : '.',
	    (m->leds & BRIDGE_LED_NUM) ? 'N' : '.',
	    (m->leds & BRIDGE_LED_SCROLL) ? 'S' : '.',
	    m->bonds, BRIDGE_MAX_BONDS);

	for (int i = 0; i < BRIDGE_MAX_KEYBOARDS; i++) {
		const struct ui_kbd *k = &m->kbd[i];

		if (k->state == UI_KBD_NONE) {
			continue;
		}
		connected++;
		if (shown >= UI_ROWS - 1) {
			continue;
		}

		struct row *r = &rows[1 + shown++];

		put(r, "%c %02X%02X%02X%s", k->state == UI_KBD_CONNECTED ? '*' : 'o',
		    k->addr_tail[0], k->addr_tail[1], k->addr_tail[2], k->muted ? " M" : "");
		r->invert = k->flash;
	}

	if (connected > shown) { /* no room for all of them on this font */
		put(&rows[UI_ROWS - 1], "+%u more", connected - shown + 1);
	}
	if (connected == 0) {
		put(&rows[1], "No keyboard");
		put(&rows[2], "Button: pair");
	}
}

static void build_pairing(const struct ui_model *m, struct row rows[UI_ROWS])
{
	put(&rows[0], "PAIRING %3us", m->seconds_left);

	if (m->passkey_valid) {
		put(&rows[1], "Type on kbd:");
		put(&rows[2], "%06u", m->passkey);
	} else {
		put(&rows[1], "Wake keyboard");
		put(&rows[2], "hold it close");
	}

	int level = 0;

	if (m->rssi != 0) { /* -90 dBm .. -30 dBm -> 0..10 */
		level = CLAMP((m->rssi + 90) / 6, 0, 10);
	}
	rows[3].text[0] = '[';
	for (int i = 0; i < 10; i++) {
		rows[3].text[1 + i] = i < level ? '#' : '.';
	}
	rows[3].text[11] = ']';
}

static void render(const struct ui_model *m)
{
	struct row rows[UI_ROWS] = {0};

	switch (m->screen) {
	case UI_PAIRING:
		build_pairing(m, rows);
		break;
	case UI_MESSAGE:
		put(&rows[1], "%s", m->msg[0]);
		put(&rows[2], "%s", m->msg[1]);
		break;
	default:
		build_home(m, rows);
		break;
	}

	cfb_framebuffer_clear(disp, false);
	for (int i = 0; i < UI_ROWS; i++) {
		if (rows[i].text[0] == '\0') {
			continue;
		}
		cfb_print(disp, rows[i].text, 0, i * font_h);
		if (rows[i].invert) {
			cfb_invert_area(disp, 0, i * font_h, UI_COLS * font_w, font_h);
		}
	}
	cfb_framebuffer_finalize(disp);
}

void ui_update(const struct ui_model *m)
{
	k_mutex_lock(&model_lock, K_FOREVER);
	model = *m;
	k_mutex_unlock(&model_lock);
	k_sem_give(&redraw);
}

static void ui_thread(void *a, void *b, void *c)
{
	struct ui_model snap;

	while (true) {
		k_sem_take(&redraw, K_MSEC(UI_REFRESH_MS));

		k_mutex_lock(&model_lock, K_FOREVER);
		snap = model;
		k_mutex_unlock(&model_lock);

		render(&snap);
	}
}

K_THREAD_STACK_DEFINE(ui_stack, 2048);
static struct k_thread ui_thread_data;

int ui_init(void)
{
	if (!device_is_ready(disp)) {
		LOG_ERR("Display not ready");
		return -ENODEV;
	}

	if (display_set_pixel_format(disp, PIXEL_FORMAT_MONO10) != 0 &&
	    display_set_pixel_format(disp, PIXEL_FORMAT_MONO01) != 0) {
		LOG_ERR("No usable pixel format");
		return -ENOTSUP;
	}

	int err = cfb_framebuffer_init(disp);

	if (err) {
		LOG_ERR("CFB init failed (%d)", err);
		return err;
	}

	/* Pick the largest font that still gives 12 columns. */
	int fonts = cfb_get_numof_fonts(disp);
	int x_res = cfb_get_display_parameter(disp, CFB_DISPLAY_WIDTH);

	for (int i = 0; i < fonts; i++) {
		uint8_t w, h;

		if (cfb_get_font_size(disp, i, &w, &h) == 0 && x_res / w >= UI_COLS &&
		    h * UI_ROWS <= cfb_get_display_parameter(disp, CFB_DISPLAY_HEIGHT) &&
		    w * h > font_w * font_h) {
			font_w = w;
			font_h = h;
			cfb_framebuffer_set_font(disp, i);
		}
	}
	if (font_w == 0) {
		LOG_ERR("No suitable font");
		return -ENOTSUP;
	}

	cfb_framebuffer_clear(disp, true);
	display_blanking_off(disp);

	k_thread_create(&ui_thread_data, ui_stack, K_THREAD_STACK_SIZEOF(ui_stack), ui_thread,
			NULL, NULL, NULL, K_PRIO_PREEMPT(10), 0, K_NO_WAIT);
	k_thread_name_set(&ui_thread_data, "ui");

	return 0;
}
