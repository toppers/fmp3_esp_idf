#!/bin/bash
# seam-C5(ESP32-C5/RV32): 実 ESP-IDF の 2nd-stage bootloader + partition-table だけを
# repo 内の esp-idf submodule から建てる。アプリ（FMP3 seam イメージ）は別途
# 構築する（cmake -DA1_CHIP=esp32c5 -DA1_C5_SEAM=ON -> build/<dir>/xip/app_xip.bin）。
#
# 型は esp/boot/build_seam_c6_bootloader_esp32c6.sh（C6 段2）と同じ。差分:
#   (1) ターゲットが esp32c5、プロジェクトが esp/boot/seam_c5
#   (2) 末尾の記録に CONFIG_ESP32C5_REV_MIN_FULL / REV_MAX_FULL と
#       CONFIG_BOOTLOADER_WDT_ENABLE を足した（C5 は bootloader offset が 0x2000 =
#       Kconfig.projbuild:11。台本 flash_and_capture_c5_usj.sh はここで表示した値を使う）。
#   ツールチェーンは riscv32-esp-elf esp-14.2.0_20260121（C6/P4 と共用。IDF v5.5.4 の
#   tools/cmake/tool_version_check.cmake が 20260121 に限定する）。
set -eu
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
source "$REPO/esp/boot/esp_idf_env.sh"          # -> $ESPIDF

RISCV_BIN="${C5_IDF_RISCV_TOOLCHAIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin}"
[ -d "$RISCV_BIN" ] || { echo "riscv ツールチェーンが無い: $RISCV_BIN" >&2; exit 1; }
export PATH="$RISCV_BIN:$PATH"
export IDF_PATH="$ESPIDF"
export IDF_TOOLS_PATH="$HOME/tools/espressif"

PROJ="$REPO/esp/boot/seam_c5"
cd "$PROJ"
. "$IDF_PATH/export.sh"
idf.py set-target esp32c5
idf.py bootloader partition-table
echo "=== artifacts ==="
ls -l build/bootloader/bootloader.bin build/partition_table/partition-table.bin
sha256sum build/bootloader/bootloader.bin build/partition_table/partition-table.bin

# assert(rom_index == 2) が**この bootloader で生きている**ことの確認。
# 生きていないなら「2 本ちょうど」という制約自体が消えるので、どちらであるかを毎回記録する。
echo "=== assert(rom_index == 2) の生死 ==="
if strings -a build/bootloader/bootloader.elf | grep -q 'rom_index == 2'; then
    echo "  LIVE: bootloader.elf に \"rom_index == 2\" の assert 文字列が実在する"
else
    echo "  ABSENT: assert 文字列が無い（NDEBUG 等で落ちている可能性。設計前提が変わる）"
fi
grep -c 'NDEBUG' build/bootloader/compile_commands.json | sed 's/^/  -DNDEBUG 件数: /'
grep -E '^CONFIG_COMPILER_OPTIMIZATION_ASSERTION_LEVEL=' "$PROJ/sdkconfig" | sed 's/^/  /'

# 段2 の台本（cmake/a1_c5_seam_image.sh、esp/boot/flash_and_capture_c5_usj.sh）が使う値
# （決め打ちしない。ここで実測して表示する）。
# fix round 1（finding 8）: `grep | sed` は sed の終了コードになり、キーが無くても rc=0 で
# 通ってしまう（playbook）。表示するキーは 1 つでも無ければ非 0 で終える（fail-closed）。
# CONFIG_BOOTLOADER_WDT_ENABLE=y も非 0（FMP3 は WDT を止めないのでリブートループになる）。
show_cfg() {
    local key="$1" line
    line="$(grep -E "^${key}=" "$PROJ/sdkconfig" || true)"
    [ -n "$line" ] || { echo "  ** ${key} が sdkconfig に無い（段2 の台本が使う値。fail-closed）**" >&2; return 1; }
    echo "  $line"
}
echo "=== 段2 の台本が使う sdkconfig 値 ==="
_cfg_rc=0
show_cfg CONFIG_BOOTLOADER_OFFSET_IN_FLASH || _cfg_rc=1
show_cfg CONFIG_MMU_PAGE_SIZE             || _cfg_rc=1
show_cfg CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || _cfg_rc=1
if grep -qE '^CONFIG_BOOTLOADER_WDT_ENABLE=y' "$PROJ/sdkconfig"; then
    echo "  ** CONFIG_BOOTLOADER_WDT_ENABLE=y: 想定外。FMP3 は WDT を止めないのでリブートループになる（fail-closed）**" >&2
    _cfg_rc=1
elif grep -qE '^# CONFIG_BOOTLOADER_WDT_ENABLE is not set' "$PROJ/sdkconfig"; then
    echo "  # CONFIG_BOOTLOADER_WDT_ENABLE is not set"
else
    echo "  ** CONFIG_BOOTLOADER_WDT_ENABLE の行が sdkconfig に無い（fail-closed）**" >&2
    _cfg_rc=1
fi
show_cfg CONFIG_ESP32C5_REV_MIN_FULL || _cfg_rc=1
show_cfg CONFIG_ESP32C5_REV_MAX_FULL || _cfg_rc=1
_rev_min="$(grep -E '^CONFIG_ESP32C5_REV_MIN_[0-9]+=y' "$PROJ/sdkconfig" || true)"
if [ -n "$_rev_min" ]; then echo "  $_rev_min"; else
    echo "  ** CONFIG_ESP32C5_REV_MIN_<n>=y が sdkconfig に無い（fail-closed）**" >&2; _cfg_rc=1
fi
[ "$_cfg_rc" -eq 0 ] || { echo "sdkconfig の値の検査に失敗した（上の ** 行）" >&2; exit 1; }
