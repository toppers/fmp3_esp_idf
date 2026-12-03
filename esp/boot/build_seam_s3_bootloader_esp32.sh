#!/bin/bash
# seam-S3 spike: build ONLY the real ESP-IDF bootloader + partition-table for esp32,
# from the in-repo esp-idf submodule. Does NOT build the app (FMP3 hello is Task 2).
set -eu
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
source "$REPO/esp/boot/esp_idf_env.sh"          # -> $ESPIDF
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
export IDF_PATH="$ESPIDF"
export IDF_TOOLS_PATH="$HOME/tools/espressif"
PROJ="$REPO/esp/boot/seam_s3"
cd "$PROJ"
. "$IDF_PATH/export.sh"
idf.py set-target esp32
idf.py bootloader partition-table
echo "=== artifacts ==="
ls -l build/bootloader/bootloader.bin build/partition_table/partition-table.bin
