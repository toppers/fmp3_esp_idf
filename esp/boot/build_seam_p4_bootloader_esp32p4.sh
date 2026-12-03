#!/bin/bash
# seam-P4(ESP32-P4/RV32): 実 ESP-IDF の 2nd-stage bootloader ＋ partition-table だけを
# repo 内の esp-idf submodule から建てる。アプリ（FMP3 seam イメージ）は別途
#   cmake --preset seam-p4-smp && cmake --build --preset seam-p4-smp
# で建てる（-> build/seam-p4-smp/xip/app_xip.bin）。
#
# 型は esp/boot/build_seam_s3_bootloader_esp32s3.sh（S3 版）と同じ。差分は 2 点だけ:
#   (1) ターゲットが esp32p4、プロジェクトが esp/boot/seam_p4
#   (2) ツールチェーンが riscv32-esp-elf。**版は esp-14.2.0_20260121 に固定する**
#       —— ESP-IDF v5.5.4 は tools/cmake/tool_version_check.cmake:36 で
#       riscv32-esp-elf を 20260121 に限定しており、FMP3 側で使っている
#       20241119 を PATH 先頭に置くと IDF のビルドが落ちる（段2 §3-1 の実測）。
#       FMP3 本体（build_fmp3_lib.sh / CMake preset）が 20241119 を使うのとは
#       独立で、どちらも GCC 14.2.0 なので ABI は同じ。
set -eu
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
source "$REPO/esp/boot/esp_idf_env.sh"          # -> $ESPIDF

RISCV_BIN="${P4_IDF_RISCV_TOOLCHAIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin}"
[ -d "$RISCV_BIN" ] || { echo "riscv ツールチェーンが無い: $RISCV_BIN" >&2; exit 1; }
export PATH="$RISCV_BIN:$PATH"
export IDF_PATH="$ESPIDF"
export IDF_TOOLS_PATH="$HOME/tools/espressif"

PROJ="$REPO/esp/boot/seam_p4"
cd "$PROJ"
. "$IDF_PATH/export.sh"
idf.py set-target esp32p4
idf.py bootloader partition-table
echo "=== artifacts ==="
ls -l build/bootloader/bootloader.bin build/partition_table/partition-table.bin
sha256sum build/bootloader/bootloader.bin build/partition_table/partition-table.bin

# assert(rom_index == 2) が**この bootloader で生きている**ことの確認（段4 の可否判定 4-1）。
# 生きていないなら「2 本ちょうど」という制約自体が消えるので、どちらであるかを毎回記録する。
echo "=== assert(rom_index == 2) の生死 ==="
if strings -a build/bootloader/bootloader.elf | grep -q 'rom_index == 2'; then
    echo "  LIVE: bootloader.elf に \"rom_index == 2\" の assert 文字列が実在する"
else
    echo "  ABSENT: assert 文字列が無い（NDEBUG 等で落ちている可能性。設計前提が変わる）"
fi
grep -c 'NDEBUG' build/bootloader/compile_commands.json | sed 's/^/  -DNDEBUG 件数: /'
grep -E '^CONFIG_COMPILER_OPTIMIZATION_ASSERTION_LEVEL=' "$PROJ/sdkconfig" | sed 's/^/  /'
