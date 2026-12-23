# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# Bauen mit dem offiziellen Raspberry-Pi-Pico-SDK (siehe README.md):
#   export PICO_SDK_PATH=/pfad/zum/pico-sdk
#   mkdir build && cd build && cmake .. && make
cmake_minimum_required(VERSION 3.13)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(win95os_akku C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()
add_executable(win95os_akku akku.c)
target_link_libraries(win95os_akku pico_stdlib hardware_i2c)
pico_enable_stdio_usb(win95os_akku 1)
pico_enable_stdio_uart(win95os_akku 0)
pico_add_extra_outputs(win95os_akku)
