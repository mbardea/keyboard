# BLE keyboard bridge (nice!nano, nRF Connect SDK)

Several BLE keyboards (ZMK, e.g. Sofle) -> nRF52840 central -> **one** USB HID keyboard for the PC.
The PC's own Bluetooth stack is not involved.

**Status: builds with NCS v3.4.2. Untested on hardware.**

## Wiring (nice!nano, pro micro pin numbers)

| Part | Pin |
|---|---|
| OLED SSD1306 128x64 I2C, SDA | 2 (P0.17) |
| OLED SCL | 3 (P0.20) |
| Button to GND | 4 (P0.22) |

Free for later: 5 (P0.24), 6 (P1.00), 7 (P0.11), 8 (P1.04), 9 (P1.06). SH1106 panel: change the
compatible in `app.overlay` to `sinowealth,sh1106`. I2C address 0x3c (change `reg`/node name for 0x3d).

## Build and flash

From an NCS v3.4.2 toolchain shell (`nrfutil sdk-manager toolchain launch --ncs-version v3.4.2 -- bash`):

    export ZEPHYR_BASE=~/ncs/v3.4.2/zephyr
    west build -b nice_nano/nrf52840 --no-sysbuild -d build .

Double-tap reset (`NICENANO` drive appears), copy `build/zephyr/zephyr.uf2` onto it.

Debug build with logs on a USB serial port (second interface, HID keeps working):

    west build -b nice_nano/nrf52840 --no-sysbuild -d build-log . -- \
        -DEXTRA_CONF_FILE=usb_log.conf -DEXTRA_DTC_OVERLAY_FILE=usb_log.overlay

## Use

* **Short press**: pairing mode (`PAIRING`, 60 s). Wake the Sofle and hold it next to the bridge
  (RSSI >= `CONFIG_BRIDGE_PAIR_MIN_RSSI`, default -55 dBm). If the keyboard asks for a passkey it is shown
  on the OLED; type it on the keyboard. Short press again cancels.
* **Hold 5 s**: forget all keyboards.
* Saved keyboards (max 10) reconnect by themselves when woken; up to 4 are connected at once.
* Home screen: `USB`/`SLP`/`---`, Caps/Num/Scroll (`C N S`), saved count; below, connected keyboards
  (`*` connected, `o` connecting, last 3 address bytes, row flashes on key press).
* A keyboard that lost its bond shows `RE-PAIR NEEDED`; the bridge drops its stale bond.

## Options (`Kconfig`)

`BRIDGE_MAX_KEYBOARDS` (4), `BRIDGE_MAX_BONDS` (10), `BRIDGE_PAIR_MIN_RSSI` (-55), `BRIDGE_PAIR_TIMEOUT_S` (60),
`BRIDGE_USB_LOG` (off; use `usb_log.conf`).

## Assumptions (not proven on hardware)

* Input reports are decoded from the keyboard's HID report map (Keyboard + Consumer pages). If the map
  cannot be read, ZMK defaults are assumed (id 1 body `[mods][reserved][6 keys | bitmap]`, id 2 6x8 or 6x16 bit).
* ZMK reconnects with directed or undirected advertising; the bridge connects to any bonded address it sees.
* Pairing is LE Secure Connections only (Zephyr default `BT_SMP_SC_PAIR_ONLY`); ZMK qualifies.
* `CONFIG_BT_PRIVACY=n`: ZMK uses no private addresses; this also avoids the controller resolving-list limit.
* Connection events are limited to 2.5 ms so four links fit in a 15 ms interval.
* USB boot protocol path (BIOS) and remote wakeup are untested.
* LED sync to the keyboards needs `CONFIG_ZMK_HID_INDICATORS=y` on the keyboards.

`boards/nicekeyboards/nice_nano/` is derived from ZMK (MIT), see `NOTICE`.
