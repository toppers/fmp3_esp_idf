#
#  ESP32-C5（RISC-V RV32IMAC、単一コア、CLIC）用 CMake ツールチェーンファイル
#
#  使い方（段1、受け皿の骨格。preset は足していない）:
#    export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin:$PATH"
#    cmake -S <repo> -B build/c5-stage1 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/toolchain-riscv-esp32c5.cmake \
#      -DA1_CHIP=esp32c5
#    cmake --build build/c5-stage1
#
#  出典: cmake/toolchain-riscv-esp32c6.cmake（C6 段1）の写し。c6 -> c5 の
#  置換のみで、ツールチェーンの版は C6 と同じ esp-14.2.0_20260121（PLAN.md D1:
#  ESP-IDF v5.5.4 の tools/tools.json が riscv32-esp-elf をこの版に固定しており、
#  C6/P4 の preset environment と同じ、M5Stack `esp-rv32/2601` とも同版。
#  asp3_esp_idf は 2026-08-21 の M5StampC5 実機（sample1/wifi_dhcp）を同版で通した）。
#  20241119（P4 が名指しする版）と 20260121 が同居しており glob は後者を拾うが、
#  取り違えを止めるため末尾で版を検査する（C6 と同じ）。
#
#  -march/-mabi/-mcmodel/specs はここに書かない。それはチップ層の決定であり、
#  fmp3/arch/riscv_gcc/esp32c5/chip.cmake が持つ（esp32c6/chip.cmake と同じ分担）。
#
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv)

#  ベアメタルなのでリンクを伴う try_compile は成立しない
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT DEFINED RISCV_TOOLCHAIN_PREFIX)
    set(RISCV_TOOLCHAIN_PREFIX riscv32-esp-elf-)
endif()

set(CMAKE_C_COMPILER   ${RISCV_TOOLCHAIN_PREFIX}gcc)
set(CMAKE_ASM_COMPILER ${RISCV_TOOLCHAIN_PREFIX}gcc)
set(CMAKE_AR           ${RISCV_TOOLCHAIN_PREFIX}ar)
set(CMAKE_NM           ${RISCV_TOOLCHAIN_PREFIX}nm)
set(CMAKE_OBJCOPY      ${RISCV_TOOLCHAIN_PREFIX}objcopy)
set(CMAKE_OBJDUMP      ${RISCV_TOOLCHAIN_PREFIX}objdump)

if(NOT DEFINED FMP3_EXPECTED_TOOLCHAIN_MACHINE)
    set(FMP3_EXPECTED_TOOLCHAIN_MACHINE "riscv32-esp-elf")
endif()

#
#  toolchain の版を configure 時に固定する（20241119 と 20260121 が同居し、
#  glob は後者を拾う。ここでは前者を拾ってしまう事故を止める）。
#
execute_process(COMMAND ${CMAKE_C_COMPILER} --version OUTPUT_VARIABLE _c5_gcc_ver ERROR_QUIET)
if(NOT _c5_gcc_ver MATCHES "esp-14\\.2\\.0_20260121")
    message(FATAL_ERROR
        "ESP32-C5 のビルドは riscv32-esp-elf esp-14.2.0_20260121 に固定する。\n"
        "  実際の gcc: ${_c5_gcc_ver}\n"
        "  PATH の先頭に $HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin を置くこと。")
endif()
