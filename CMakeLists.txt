cmake_minimum_required(VERSION 3.13)

# RP2350B board header from the pinned BSP. Do NOT pass -DPICO_BOARD on the
# command line (wilibsp/AGENTS.md, invariant 1).
set(PICO_BOARD freewili2 CACHE STRING "Board type")
list(APPEND PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_LIST_DIR}/wilibsp/bsp/boards")

# agentio: remote input injection + screen capture for E2E verification.
option(FW2_AGENTIO "Build the agentio remote-control/capture harness" ON)

set(PICO_PIO_USB_PATH "${CMAKE_CURRENT_LIST_DIR}/wilibsp/bsp/third_party/Pico-PIO-USB")
include(pico_sdk_import.cmake)
project(lgremote C CXX ASM)
set(CMAKE_C_STANDARD 11)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
pico_sdk_init()

add_subdirectory(wilibsp/bsp)

add_executable(lgremote src/main.c)
target_link_libraries(lgremote PRIVATE freewili2_bsp)
# SENSORS is zone 1, which also carries the I/O expander that gates the IR
# rail (ioexp_ir_pwr).
fw2_display_app(lgremote
    POWER_ZONES DISPLAY SENSORS
    VERSION 002
    DESCRIPTION "LG TV and Roku infrared remote: power, volume, channels, navigation, number pad and media keys"
    REPOSITORY "https://github.com/Ytuf/lgremote")
