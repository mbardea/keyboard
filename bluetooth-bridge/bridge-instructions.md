# CLAUDE.md: BLE keyboard bridge (nice!nano, nRF Connect SDK)

Read this fully before changing anything. It is the hand-off from the session that wrote the first version.

## What this project is

A bridge between several **BLE keyboards** and a **PC**. It runs on a **nice!nano
(nRF52840)** with an **SSD1306 OLED** and a button, under the **nRF Connect SDK (Zephyr)**.

* The bridge is a BLE **central**: it bonds keyboards (the user's are **Sofle, ZMK firmware**) and
  keeps up to **4 connected at once**, with up to **10 saved (bonded)**. Most saved keyboards are
  asleep (ZMK deep-sleeps and disconnects); they reconnect on their own when woken.
* It merges all connected keyboards' key presses into **one USB HID keyboard** for the PC
  (NKRO bitmap + consumer/media keys + LED output; 8-byte boot report when the host selects boot protocol).
* The reason it exists: the user does not trust the PC's Bluetooth stack and wants the nRF stack in between.

## Status: IMPORTANT

**The code has never been compiled or run.** It was written without an ARM toolchain or an NCS
workspace, by reading headers from `sdk-nrf` and Zephyr `main`. Treat it as a careful first draft.
Do not describe anything as working until you have built it and, where it concerns hardware, the
user has confirmed it on the device. Say "builds" or "untested on hardware" accurately.

## Layout

| Path | Purpose |
|---|---|
| `src/main.c` | BLE central (scan, connect, bond, discovery, HoG client), ZMK report parsing, merging, button, UI model |
| `src/usb_kbd.c` | USB device (new device stack), HID descriptor, report/boot protocol, LED output, remote wakeup |
| `src/ui.c` | OLED drawing with the character framebuffer (CFB), 10x16 font = 12 cols x 4 rows |
| `src/bridge.h` | shared types: `struct kbd_state`, `struct ui_model`, limits |
| `app.overlay` | SSD1306 on i2c0, button (alias `sw0`, pro_micro pin 4), `zephyr,hid-device` node |
| `prj.conf`, `Kconfig` | configuration and project options (`CONFIG_BRIDGE_*`) |
| `boards/nicekeyboards/nice_nano/` | nice!nano board definition vendored from ZMK (MIT). Keep its license file. |
| `README.md` | user-facing wiring, usage, assumptions |

Wiring: OLED SDA pin 2 (P0.17), SCL pin 3 (P0.20) (fixed by the board's i2c0 pinctrl); button pin 4 (P0.22) to GND.

## Build

From an NCS toolchain shell (v3.x or newer):

    west build -b nice_nano/nrf52840 --no-sysbuild -d build .

Flash: double-tap reset so the `NICENANO` drive appears, copy `build/zephyr/zephyr.uf2` onto it.
There is no debugger on a nice!nano; see "Debugging" below.

## Task 1: make it build (do this first)

1. Run the build, fix errors and warnings. The most likely problems are API differences between the
   Zephyr `main` the code was written against and the NCS-bundled Zephyr:
   * the **new USB device stack** (`CONFIG_USB_DEVICE_STACK_NEXT`, `usbd_*`, `usbd_hid.h`,
     `struct hid_device_ops`): compare with `zephyr/samples/subsys/usb/hid-keyboard` **in the installed SDK**;
   * **CFB** (`zephyr/display/cfb.h`): compare with `zephyr/samples/subsys/display/cfb`;
   * **HoG client** (`bluetooth/services/hogp.h`): compare with `nrf/samples/bluetooth/central_hids`;
   * Kconfig symbols in `prj.conf` (check the log for "undefined symbol" / "assigned value" warnings).
2. When something differs, **match the installed SDK's samples**, not the existing code. Do not add
   workarounds that hide a real API mismatch.
3. Do not use `samples/subsys/usb/common/sample_usbd_init.c`; samples' helpers may not be used by applications.
   `usb_kbd.c` has its own device setup on purpose.
4. Keep changes small and explain each non-trivial fix in the commit/summary.

## Task 2: bring-up on hardware (guide the user step by step)

Ask the user to confirm each step before moving on; add logging where it helps.

1. Display shows the 4-row screen (if blank: check wiring, I2C address 0x3c vs 0x3d, SSD1306 vs SH1106 in `app.overlay`).
2. PC enumerates "BLE Keyboard Bridge" (VID/PID 1209:0001, pid.codes test ID, fine for personal use).
3. Short button press: pairing mode (`PAIR..`); pair **one** Sofle (hold it next to the bridge, RSSI >= `CONFIG_BRIDGE_PAIR_MIN_RSSI`).
4. Keys typed on it reach the PC. Check modifiers, repeated keys, many keys at once, media keys.
5. Pair a second keyboard; type on both at the same time (merge), release in different orders (no stuck keys).
6. Disconnect/sleep a keyboard while a key is held: the key must be released on the PC.
7. Caps/Num Lock LEDs reach the keyboards (needs `CONFIG_ZMK_HID_INDICATORS=y` on the keyboards).
8. BIOS/UEFI: keyboard works (boot protocol path). Also test a PC suspend/resume (remote wakeup).
9. Reconnect after keyboard deep sleep; after bridge power cycle; after the user clears the bond on the keyboard
   (expected: `RE-PAIR NEEDED`, bridge drops its stale bond).
10. Four keyboards connected at once; then a bond list of ~10.

## Assumptions to VERIFY against real devices (not proven)

* **ZMK report formats** (in `parse_keyboard` / `parse_consumer`): keyboard report ID 1 body is
  `[mods][reserved][6 keys]` (8 bytes, HKRO default) or `[mods][reserved][bitmap, bit n = usage n]` (NKRO);
  consumer report ID 2 is 6 x 8-bit usages (6 bytes) or 6 x 16-bit (12 bytes). Confirm by logging report
  sizes/IDs on the real Sofle, ideally by reading the report map (`bt_hogp_map_read`). If it does not match,
  fix the parser or implement a small report-map-driven parser.
* ZMK reconnects with **directed advertising** to the saved host (`scan_filter_no_match` handles it).
  Verify that a sleeping keyboard really reconnects without pairing mode.
* **`CONFIG_BT_PRIVACY=n`** on purpose: ZMK does not use private addresses, and the controller resolving list is
  small (8 entries on the Zephyr LL; unverified for the SoftDevice Controller) which would cap the bond count.
* `CONFIG_BT_HOGP_REPORTS_MAX=24`: the HoG client report pool is **shared by all keyboards** (default 8 was too small).
* The USB boot-protocol path (`set_protocol_cb`, `build_boot_report`) is untested.
* RAM/latency with 4 connections plus USB and display has not been measured.

## Design decisions (do not change without asking the user)

* Bonds (10) and simultaneous connections (4) are separate limits: `BRIDGE_MAX_BONDS` / `BRIDGE_MAX_KEYBOARDS`.
* One merged USB keyboard, not several USB keyboards.
* Pairing only accepts an unbonded keyboard that is **close** (RSSI threshold), so it never pairs somebody else's.
* The bridge is DisplayOnly for pairing: it shows the passkey on the OLED and the user types it on the keyboard.
* Per-keyboard state is cleared on disconnect and the merged report is republished (prevents stuck keys).
* `usb_kbd.c` clears the dirty flags together with the state snapshot (avoids lost updates); keep that property.
* Never `return`/`break` inside a `K_SPINLOCK` block.

## Task 3 (after 1 and 2 work): the management UI

**First ask the user which control they want: a rotary encoder with push switch (turn/click/hold), or three
buttons (up/down/select).** The design is the same; pins and input code differ. Use Zephyr's input
subsystem or the nRF QDEC for the encoder, and check what the installed NCS provides. Free pins: 5 (P0.24), 6 (P1.00), 7 (P0.11), 8 (P1.04), 9 (P1.06); pin 4 is the current button.

Design the user agreed to:

* **Home screen** (default): header with USB state, Caps/Num/Scroll lock, and saved count (`8/10`). Below,
  only the **connected** keyboards (`●` connected, `○` connecting), a muted marker `M`, and a short
  inverted flash (~200 ms) on a row when that keyboard sends a key (shows who is feeding the PC).
* **Keyboards list**: all saved keyboards (scrolling) plus a last row `+ Add keyboard`. `zz` = asleep/out of range.
  Click a keyboard: actions **Mute/Unmute**, **Forget**, **Back**. **Forget** needs confirmation: "Forget #3? Hold to
  confirm" (1 s hold confirms, short press cancels). Only that one bond is removed (`bt_unpair(BT_ID_DEFAULT, addr)`).
* **Pairing screen**: instruction text, signal-strength bar, 60 s countdown, passkey if needed, result `Added #4`,
  then back to the list with the cursor on the new keyboard. Long press cancels.
* Every screen returns to Home after ~15 s without input. Hold 5 s on Home keeps "forget all" as a safety net.
* Each bond gets a **permanent number #1..#10** at pairing time (all Sofles share the same GAP name), stored in
  flash together with the **mute flag** (Zephyr settings, own subtree, e.g. `bridge/kb/<n>`). The keyboard's GAP
  device name is shown next to the number when known.
* A muted keyboard stays connected but its reports are ignored by `merge_publish()` (and its keys are released).
* Use a **smaller font** (about 6x8, 21 cols x 8 rows) so the header and a longer list fit; the default CFB
  fonts are 10x16 or larger, so this needs a custom CFB font or LVGL. Pick the lighter option and keep RAM in mind.
* Structure the UI as its own state machine fed by an input event queue; do not block in BLE callbacks.

## Debugging

* There is no SWD probe on a nice!nano. Add an **optional** second USB interface (CDC ACM) for the Zephyr
  console/logs behind a Kconfig option (`CONFIG_BRIDGE_USB_LOG`, default off), using the new USB stack's CDC ACM class.
  Do not leave it enabled by default, and make sure HID still works with it enabled.
* Useful logs: HoG report ID/size/type per input report, security level changes, scan/connect decisions, USB protocol/idle events.
* If you add a debugger-less crash aid (e.g. fault log to flash), keep it optional.

## Working rules

* Follow Zephyr C style (tabs, snake_case, `LOG_MODULE_REGISTER`), match the existing code.
* Keep the vendored board and its MIT license file; keep `NOTICE` accurate.
* Do not commit, push or tag unless the user asks. Do not change the USB VID/PID defaults.
* When you cannot verify something without the hardware, say so and give the user a concrete test to run.
* Update `README.md` when behaviour, wiring or Kconfig options change.

## Starter prompt for the user to paste into Claude Code

> Read CLAUDE.md. Build the project with the nice!nano target and fix whatever fails to compile, following
> the samples in my installed SDK. Do not change the design. When it builds, give me a step-by-step hardware
> bring-up checklist and wait for my results before changing behaviour.
