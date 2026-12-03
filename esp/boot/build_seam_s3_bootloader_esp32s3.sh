#!/bin/bash
# seam-S3 LX7: build ONLY the real ESP-IDF bootloader + partition-table for esp32s3,
# from the in-repo esp-idf submodule. Does NOT build the app (FMP3 hello別途).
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
PROJ="$REPO/esp/boot/seam_s3_lx7"
#  フラッシュ容量（2026-11-17 追加。Cardputer ADV は 8MB）。既定 16MB は従来と同じ
#  手順・同じ出力先（build/）。16MB 以外は出力先と sdkconfig を build_<size>/ へ分け，
#  既存の build/ と sdkconfig を一切触らない。
FLASH_SIZE="${FLASH_SIZE:-16MB}"
cd "$PROJ"
. "$IDF_PATH/export.sh"
if [ "$FLASH_SIZE" = "16MB" ]; then
    idf.py set-target esp32s3
    idf.py bootloader partition-table
    B=build
else
    B="build_${FLASH_SIZE}"
    #  上書き用の defaults はビルドディレクトリの外に置く（idf.py は CMake の
    #  ビルドディレクトリでない所に余計なファイルがあると作業を拒む）。
    C="$PROJ/build_${FLASH_SIZE}.cfg"
    mkdir -p "$C"
    printf 'CONFIG_ESPTOOLPY_FLASHSIZE_16MB=n\nCONFIG_ESPTOOLPY_FLASHSIZE_%s=y\n' "$FLASH_SIZE" > "$C/sdkconfig.flashsize"
    idf.py -B "$B" -D IDF_TARGET=esp32s3 -D SDKCONFIG="$C/sdkconfig" \
        -D SDKCONFIG_DEFAULTS="$PROJ/sdkconfig.defaults;$C/sdkconfig.flashsize" \
        bootloader partition-table
    grep -E '^CONFIG_ESPTOOLPY_FLASHSIZE_' "$C/sdkconfig"
fi
echo "=== artifacts ==="
ls -l "$B/bootloader/bootloader.bin" "$B/partition_table/partition-table.bin"
