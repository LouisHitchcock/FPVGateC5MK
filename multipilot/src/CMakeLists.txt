idf_component_register(
    SRCS "main.cpp" "scanner.cpp" "bench.cpp" "console.cpp" "node.cpp" "node_core.cpp" "node_view.cpp" "ota_port.cpp"
         "uart_link.cpp" "rh_usb.cpp" "link.cpp" "frame.cpp" "radio.cpp" "dump.cpp" "meter.cpp" "health.cpp" "store.cpp"
         "antenna.cpp" "status_led.cpp" "early_boot.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_wifi esp_phy nvs_flash esp_event esp_timer heap esp_driver_usb_serial_jtag esp_driver_uart
                  app_update esp_app_format esp_hw_support esp_driver_tsens mbedtls esp_driver_gpio esp_driver_rmt)

# Board settings from ../CMakeLists.txt, and options a platformio.ini env can
# pass in board_build.cmake_extra_args; PlatformIO's build_flags don't reach
# these sources in an ESP-IDF build.
foreach(name NODE_UART_TX_PIN NODE_UART_RX_PIN C5_RH_MEDIAN_MS BENCH_UART_RECOVERY BENCH_TX_PAD_CYCLE NODE_RH_UART)
    if(DEFINED ${name})
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ${name}=${${name}})
    endif()
endforeach()
if(BOARD_ANTENNA_SWITCH)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5ZERO_ANT=1)
endif()
if(BOARD_LED STREQUAL "xiao")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE STATUS_LED_XIAO=1)
endif()

# early_boot.cpp stands in for these IDF start-up functions. A missing wrapper
# is a link error, so the workarounds cannot drop out unnoticed.
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_rtc_init" "-Wl,--wrap=esp_perip_clk_init")
