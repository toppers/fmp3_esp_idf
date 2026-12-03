#
#  ESP32-C3（RISC-V RV32IMC・単一コア）用 CMake ツールチェーンファイル
#
#  使い方（段1・受け皿の骨格。preset は足していない）:
#    export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin:$PATH"
#    cmake -S <repo> -B build/c3-stage1 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/toolchain-riscv-esp32c3.cmake \
#      -DA1_CHIP=esp32c3
#    cmake --build build/c3-stage1
#
#  型は cmake/toolchain-riscv-esp32p4.cmake を写している。P4 との違いは
#  ツールチェーンの版だけである（20241119 と 20260121 が同居しており、
#  glob は後者を拾う。P4 は前者を名指ししているため、両者を取り違えると
#  片方のビルドがもう片方の版で構成されてしまう）。C3 は 20260121 を使う
#  （ESP-IDF v5.5.4 の tools/tools.json が riscv32-esp-elf を esp-14.2.0_20260121
#  に固定しており、asp3_esp_idf も同版で C3 を検証した。P4 の 20241119 でも
#  rv32imc は建つが、供給元の版と golden の再現性を揃えるため C3 は
#  20260121 に固定する）。
#
#  ★C3 は **RV32IMC**（A 拡張を持たない）。FMP3 共通部のロックは既定で
#  アトミック命令を使うが、2026-09-23 に fmp3_core へ「A 拡張なし（単一コア）
#  向けの test-and-set」を足したのでこのチップでも建つ
#  （arch/riscv_gcc/common/riscv_insn.h の riscv_tas_uint32 を読むこと）。
#
#  -march/-mabi/-mcmodel/specs はここに書かない。それはチップ層の決定であり、
#  fmp3/arch/riscv_gcc/esp32c3/chip.cmake が持つ（esp32c6/chip.cmake と同じ分担）。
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
#  toolchain の版を configure 時に固定する（PLAN.md §8-e: 20241119 と 20260121 が同居し、
#  glob は後者を拾う。ここでは前者を拾ってしまう事故を止める）。
#
execute_process(COMMAND ${CMAKE_C_COMPILER} --version OUTPUT_VARIABLE _c3_gcc_ver ERROR_QUIET)
if(NOT _c3_gcc_ver MATCHES "esp-14\\.2\\.0_20260121")
    message(FATAL_ERROR
        "ESP32-C3 のビルドは riscv32-esp-elf esp-14.2.0_20260121 に固定する。\n"
        "  実際の gcc: ${_c3_gcc_ver}\n"
        "  PATH の先頭に $HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin を置くこと。")
endif()
