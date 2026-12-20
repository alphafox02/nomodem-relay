set(repo ${CMAKE_CURRENT_LIST_DIR}/..)
set(nomodem ${repo}/nomodem)

# main.c is the relay; at its end the lab's USB console from NoModem (SIM upload by nomodem/scripts/load_sim.py,
# `version`). A product loads its SIM with lte_netif_set_sim from its own storage.
idf_component_register(SRCS "main.c" "wired.c" "${nomodem}/apps/lab_shell.c"
                       INCLUDE_DIRS "." "${nomodem}/apps"
                       REQUIRES lte_netif esp_netif esp_event esp_eth esp_psram lwip sdr_os esp_timer)

# The build stamp `version` prints (build_stamp.cmake): <build dir>/build_stamp/build_stamp.h.
set(stamp_h ${CMAKE_BINARY_DIR}/build_stamp/build_stamp.h)
add_custom_target(lte_build_stamp
  COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${repo} -DOUT=${stamp_h}
          -P ${repo}/build_stamp.cmake
  BYPRODUCTS ${stamp_h}
  COMMENT "Refreshing the build stamp")
add_dependencies(${COMPONENT_LIB} lte_build_stamp)
set_source_files_properties(main.c PROPERTIES COMPILE_OPTIONS "-include;${stamp_h}"
                                              OBJECT_DEPENDS ${stamp_h})
