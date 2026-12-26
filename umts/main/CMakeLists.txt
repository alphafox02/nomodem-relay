get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(apps "${root}/nomodem/apps")
set(probe "${apps}/umts_prach/main")
idf_component_register(SRCS "adapter.c" "${root}/main/wired.c" "${apps}/lab_shell.c"
                            "${probe}/probe.c" "${probe}/lab_echo.c" "${probe}/lab_udp.c"
                       INCLUDE_DIRS "." "${root}/main" "${apps}" "${probe}"
                       REQUIRES esp_driver_uart esp_sdr sdr_os umts_prach umts_ccch esp_psram
                       PRIV_REQUIRES umts_acquire umts_lab_sim esp_netif esp_event esp_eth lwip esp_timer)
target_compile_definitions(${COMPONENT_LIB} PRIVATE UMTS_WIRED_RELAY=1)
