#
#  無印 ESP32（Xtensa LX6）用 CMake ツールチェーンファイル
#
#  使い方:
#    cmake -S <repo>/fmp3_core -B <build> -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/toolchain-xtensa-esp32.cmake \
#      -DFMP3_TARGET=esp32_devkitc_gcc \
#      -DFMP3_TARGET_DIR=<repo>/target/esp32_devkitc_gcc \
#      -DFMP3_LIBRARY_ONLY=ON -DFMP3_PRC_NUM=1
#
#  S3 版との差は driver の prefix だけである（classic の Makefile.target が
#  GCC_TARGET = xtensa-esp32-elf を指定しているのに対応する）。
#
#  -dumpmachine は S3 と LX6 を区別しない（両者とも "xtensa-esp-elf"）。
#    詳細と対策は toolchain-xtensa-esp32s3.cmake のコメントを参照。
#
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR xtensa)

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT DEFINED XTENSA_TOOLCHAIN_PREFIX)
    set(XTENSA_TOOLCHAIN_PREFIX xtensa-esp32-elf-)
endif()

set(CMAKE_C_COMPILER   ${XTENSA_TOOLCHAIN_PREFIX}gcc)
set(CMAKE_ASM_COMPILER ${XTENSA_TOOLCHAIN_PREFIX}gcc)
set(CMAKE_AR           ${XTENSA_TOOLCHAIN_PREFIX}ar)
set(CMAKE_NM           ${XTENSA_TOOLCHAIN_PREFIX}nm)
set(CMAKE_OBJCOPY      ${XTENSA_TOOLCHAIN_PREFIX}objcopy)
set(CMAKE_OBJDUMP      ${XTENSA_TOOLCHAIN_PREFIX}objdump)

if(NOT DEFINED FMP3_EXPECTED_TOOLCHAIN_MACHINE)
    set(FMP3_EXPECTED_TOOLCHAIN_MACHINE "xtensa-esp-elf")
endif()
