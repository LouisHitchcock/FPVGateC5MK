# FPVGate C5MK firmware: an ESP-IDF project (PlatformIO framework = espidf).
# The version and everything that differs between boards are set here; the
# settings the modules share are in src/config.h.
cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED C5MK_VERSION)
    set(C5MK_VERSION 1.3.1)
endif()

# The board (platformio.ini passes -DNODE_BOARD=<name>):
#   pins          the link UART, "<rx> <tx>" (C5 GPIOs)
#   led           ws2812: Waveshare's RGB LED; xiao: XIAO's yellow LED
#   ant           1: Waveshare's antenna switch on GPIO26 ("ant" command)
#   uart0_console 0: the link uses UART0's console pads, so no IDF console
if(NOT DEFINED NODE_BOARD)
    set(NODE_BOARD c5zero)
endif()
#              pins   led     ant  uart0_console
set(c5zero     4  5   ws2812  1    1)   # Waveshare ESP32-C5-Zero
set(c5zero1112 12 11  ws2812  0    0)   # the same on Widscan58's UART wiring
set(xiaoc5     23 24  xiao    0    1)   # Seeed XIAO ESP32-C5 on D4/D5 (legacy wiring)
set(c5mkaio    12 11  xiao    0    0)   # C5MK AIO: XIAO on D6/D7
set(board_defaults 4 5 ws2812 0 1)      # any other name
if(NODE_BOARD MATCHES "^(c5zero|c5zero1112|xiaoc5|c5mkaio)$")
    set(board_defaults ${${NODE_BOARD}})
endif()
list(GET board_defaults 0 rx_pin)
list(GET board_defaults 1 tx_pin)
list(GET board_defaults 2 BOARD_LED)
list(GET board_defaults 3 BOARD_ANTENNA_SWITCH)
list(GET board_defaults 4 uart0_console)
# A port can keep a board's name and pass only its own pins.
if(NOT DEFINED NODE_UART_RX_PIN)
    set(NODE_UART_RX_PIN ${rx_pin})
endif()
if(NOT DEFINED NODE_UART_TX_PIN)
    set(NODE_UART_TX_PIN ${tx_pin})
endif()
if(NOT DEFINED SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults")
    if(NOT uart0_console)
        list(APPEND SDKCONFIG_DEFAULTS "sdkconfig.noconsole.defaults")
    endif()
endif()

# The board goes into the image's version, "<version>+<board>", so an image
# says which board it is for: the S3 checks it before sending one over the
# link, as the boards' link pins differ.
if(NODE_RH_UART)
    string(APPEND C5MK_VERSION "-rhuart")
endif()
set(PROJECT_VER "${C5MK_VERSION}+${NODE_BOARD}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(fpvgate_c5mk)
