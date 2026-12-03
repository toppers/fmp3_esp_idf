#
#  ESP32-P4（RISC-V RV32IMAFC・デュアルコア）用 CMake ツールチェーンファイル
#
#  使い方（段1・受け皿の骨格。preset は足していない）:
#    cmake -S <repo> -B build/p4-stage1 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/toolchain-riscv-esp32p4.cmake \
#      -DA1_CHIP=esp32p4
#    cmake --build build/p4-stage1
#
#  型は cmake/toolchain-xtensa-esp32s3.cmake（43行）に合わせてある。
#  差し替えたのは 3 点だけ:
#    CMAKE_SYSTEM_PROCESSOR      xtensa      -> riscv
#    ツールのプレフィクス          xtensa-…-  -> riscv32-esp-elf-
#    FMP3_EXPECTED_TOOLCHAIN_MACHINE          -> riscv32-esp-elf
#
#  FMP3_EXPECTED_TOOLCHAIN_MACHINE は実測値である（2026-08-14 本機で確認）:
#    $ riscv32-esp-elf-gcc -dumpmachine
#    riscv32-esp-elf
#    $ riscv32-esp-elf-gcc --version | head -1
#    riscv32-esp-elf-gcc (crosstool-NG esp-14.2.0_20241119) 14.2.0
#
#  Xtensa 側にあった「-dumpmachine が S3 と LX6 を区別できない」問題は
#  P4 では起きない。ESP の RISC-V ドライバは riscv32-esp-elf 一つしか無く、
#  チップの区別は -march/-mabi（chip.cmake の決定）で付くためである。
#  したがって target.cmake 側のドライバ名照合（FMP3_XTENSA_EXPECTED_DRIVER
#  相当）は P4 には置いていない。
#
#  -march/-mabi/-mcmodel/specs はここに書かない。それはチップ層の決定であり、
#  fmp3/arch/riscv_gcc/esp32p4/chip.cmake が持つ（polarfire_soc/chip.cmake と同じ分担）。
#
#  PATH の固定（本機の実測値）:
#    $HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20241119/riscv32-esp-elf/bin
#  ※この機械には esp-14.2.0_20260121 も入っており、glob で拾うと後者が選ばれる。
#    P4 の docs が名指ししているのは 20241119 の方である（PLAN §2-2）。
#    段1 では preset を足さないので PATH の固定はこのファイルでは行わない
#    （呼び出し側が export する）。preset を足す段4 で environment に載せること。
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
