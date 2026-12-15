# A program for the Raspberry Pi Pico (RP2040), built with the Pico SDK.
# PICO_SDK_PATH names the folder of the SDK; arm-none-eabi-gcc must be on the PATH.
cmake_minimum_required(VERSION 3.13)

include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(blink C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_executable(blink blink.c)
target_link_libraries(blink pico_stdlib)

# printf goes to the USB serial port, not to the UART pins.
pico_enable_stdio_usb(blink 1)
pico_enable_stdio_uart(blink 0)

# blink.uf2, the file the board's bootloader takes, beside blink.elf.
pico_add_extra_outputs(blink)
