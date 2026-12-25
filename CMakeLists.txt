# nomodem-relay: a wired device on the ESP32-S31 Function CoreBoard's Ethernet port sends short UDP datagrams; the
# board forwards them over LTE with NoModem (the nomodem/ submodule) and passes replies back. Guide: README.md.
cmake_minimum_required(VERSION 3.22)

set(NOMODEM "${CMAKE_CURRENT_LIST_DIR}/nomodem")
if(NOT EXISTS "${NOMODEM}/components/modem/lte_netif")
  message(FATAL_ERROR "nomodem/ is empty: run `git submodule update --init`")
endif()

# Everything is vendored: no component manager, no network at configure time.
# NoModem groups its components under common/ (shared) and modem/ (the UE), as its own apps do.
set(ENV{IDF_COMPONENT_MANAGER} 0)
set(EXTRA_COMPONENT_DIRS "${NOMODEM}/components/common" "${NOMODEM}/components/modem")

# The settings the radio needs (NoModem's), then this app's own. LTE_RELAY_LAB=1 in the environment adds
# sdkconfig.lab (the radio may transmit: the cabled, shielded lab only) and the lab cell, which lives in NoModem's
# private/lab_cell as for its own apps.
set(SDKCONFIG_DEFAULTS "${NOMODEM}/components/modem/lte_netif/sdkconfig.lte"
                       "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
if(DEFINED ENV{LTE_RELAY_LAB})
  set(lab_cell "${NOMODEM}/private/lab_cell/sdkconfig.cell")
  if(NOT EXISTS "${lab_cell}")
    message(FATAL_ERROR "LTE_RELAY_LAB: no lab cell ${lab_cell} (nomodem/docs/getting-started.md, \"Your cell\")")
  endif()
  list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.lab" "${lab_cell}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Only main and what it REQUIRES (plus IDF's common components).
idf_build_set_property(MINIMAL_BUILD ON)
project(lte_relay)
