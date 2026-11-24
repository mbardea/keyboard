# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

# The vendored nice!nano board lives in this directory.
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ble_kbd_bridge)

target_sources(app PRIVATE
	src/main.c
	src/hid_map.c
	src/usb_kbd.c
	src/ui.c
)
target_include_directories(app PRIVATE src)
