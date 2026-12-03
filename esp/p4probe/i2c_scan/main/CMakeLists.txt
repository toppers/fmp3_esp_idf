idf_component_register(SRCS "i2c_scan.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_i2c esp_hw_support esp_common soc)

#
#  ボードの選択（既定 tab5）。ピンとアドレス表は i2c_scan.c 内で切り替える。
#    idf.py -DP4PROBE_BOARD=tab5 build
#
if(NOT DEFINED P4PROBE_BOARD OR "${P4PROBE_BOARD}" STREQUAL "")
    set(P4PROBE_BOARD "tab5")
endif()
if(P4PROBE_BOARD STREQUAL "tab5")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE P4PROBE_BOARD_TAB5=1)
else()
    message(FATAL_ERROR "P4PROBE_BOARD は tab5 のみ（指定=${P4PROBE_BOARD}）")
endif()
