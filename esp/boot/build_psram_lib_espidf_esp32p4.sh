#!/bin/bash
#  P4(RV32) 版: ESP-IDF の PSRAM 一式（hex 32MB / 200MHz）を libpsram.a にする。
#  ==========================================================================
#  段v-2（2026-08-16・Tab5 の PSRAM）。判定基準は
#  `非公開作業記録/20260816-tab5-display-v2/AC.md` §2-1・§3-1。
#
#  【S3 版（build_psram_lib_espidf_esp32s3.sh）との違い — 意図的である】
#  S3 版は `esp_psram.c`（system layer）と `esp_mmu_map.c` まで取り込んで
#  `esp_psram_init()` を呼ぶ形にした。P4 では **取り込まない**。理由（実測）:
#    - `esp_psram.c` は `heap_caps_add_region_with_caps` を要求する
#      ＝IDF のヒープ実装が要る。
#    - `esp_mmu_map.c` は `spi_flash_disable_interrupts_caches_and_other_cpu`
#      を要求する＝spi_flash コンポーネント一式が要る。
#    - 未定義閉包は 12 obj で **約 70**。device impl ＋ mspi timing の
#      **5 obj に絞ると 22** まで落ちる。
#  そして S3 で system layer が要った最大の理由——「PSRAM の仮想窓の**中に**
#  DROM がある」——が **P4 には構造的に無い**（flash 窓 0x40000000-0x44000000 と
#  PSRAM 窓 0x48000000-0x4C000000 は重ならない。soc.h:152-159）。
#  ⇒ MMU マップは `esp/p4shim/p4shim_psram.c` が自前で書く（mmu_hal は使う）。
#
#  【なぜフラグを書き下ろさないのか】段E の `esp/eth/build_eth_lib_espidf_esp32p4.sh`
#  と同じ: 既にある IDF ビルド（**`esp/p4supply`**）から `ninja -t commands` で
#  実際のコンパイル命令をそのまま採取し、`-o` だけ差し替える。
#  ⇒ ダミー長・レイテンシ・MPLL 周波数・チューニング方式は**常に IDF の設定と一致**する。
#
#  出力: esp/lib/psram_esp32p4_espidf/libpsram.a
#
#  使い方:  bash esp/boot/build_psram_lib_espidf_esp32p4.sh
#  環境変数: P4_SUPPLY_BUILD_DIR（採取元。既定 esp/p4supply/build）
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
BD="${P4_SUPPLY_BUILD_DIR:-$REPO/esp/p4supply/build}"
OUT="$REPO/esp/lib/psram_esp32p4_espidf"
OBJ="$OUT/obj"

die() { echo "[p4-psram-lib] 中止: $*" >&2; exit 1; }

[ -f "$BD/build.ninja" ] || die "採取元の供給ビルドが無い: $BD/build.ninja
  先に 1 度だけ建てること:
    export IDF_PATH=$REPO/esp-idf IDF_TOOLS_PATH=\$HOME/tools/espressif; . \$IDF_PATH/export.sh
    cd $REPO/esp/p4supply && idf.py build"
command -v ninja >/dev/null || die "ninja が無い（. esp-idf/export.sh を先に）"

#  供給ビルドが本当に PSRAM 有効かを確かめる（**採取元を取り違えたら黙って
#  「PSRAM 無しの世界」の .a ができる**ので、ここで fail-closed にする）。
CFG="$BD/config/sdkconfig.h"
[ -f "$CFG" ] || die "供給ビルドの sdkconfig.h が無い: $CFG"
/usr/bin/grep -q "^#define CONFIG_SPIRAM 1$"            "$CFG" || die "採取元が CONFIG_SPIRAM=y でない: $CFG"
/usr/bin/grep -q "^#define CONFIG_SPIRAM_MODE_HEX 1$"   "$CFG" || die "採取元が SPIRAM_MODE_HEX でない: $CFG"
/usr/bin/grep -q "^#define CONFIG_SPIRAM_SPEED_200M 1$" "$CFG" || die "採取元が SPIRAM_SPEED_200M でない: $CFG"
/usr/bin/grep -q "^#define CONFIG_ESPTOOLPY_FLASHFREQ_80M 1$" "$CFG" \
    || die "採取元の flash 周波数が 80M でない（>80M だと flash 側のチューニングが走り、XIP 実行中に自分の足元を壊す）: $CFG"

TC_BIN="${P4_RISCV_TOOLCHAIN:-$(ls -d "$HOME"/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin 2>/dev/null | tail -1)}"
[ -n "$TC_BIN" ] && [ -x "$TC_BIN/riscv32-esp-elf-ar" ] || die "riscv32-esp-elf が無い"
export PATH="$TC_BIN:$PATH"
AR=riscv32-esp-elf-ar
NM=riscv32-esp-elf-nm

#
#  採取する obj（**この 7 本で閉じることを nm で実測してから決めた**）。
#
#  IRAM に置くべきもの（IDF の linker.lf がそう指定している）:
#    esp_psram/linker.lf                       … esp_psram_impl_ap_hex (noflash)
#    esp_hw_support/mspi_timing_tuning/linker.lf … mspi_timing_tuning / mspi_timing_config /
#                                                  mspi_timing_by_dqs (noflash)
#  ⇒ 消費側（CMake）が `esp/p4shim/p4_iram_extra.ld` でこの 4 本を IRAM へ置く。
#     **置き忘れると「リンクは通り、キャッシュ freeze 中に flash を読みに行って固まる」。**
#
OBJS="
esp-idf/esp_psram/CMakeFiles/__idf_esp_psram.dir/device/esp_psram_impl_ap_hex.c.obj
esp-idf/esp_psram/CMakeFiles/__idf_esp_psram.dir/system_layer/esp_psram_mspi.c.obj
esp-idf/esp_hw_support/CMakeFiles/__idf_esp_hw_support.dir/mspi_timing_tuning/mspi_timing_tuning.c.obj
esp-idf/esp_hw_support/CMakeFiles/__idf_esp_hw_support.dir/mspi_timing_tuning/port/esp32p4/mspi_timing_config.c.obj
esp-idf/esp_hw_support/CMakeFiles/__idf_esp_hw_support.dir/mspi_timing_tuning/tuning_scheme_impl/mspi_timing_by_dqs.c.obj
esp-idf/esp_hw_support/CMakeFiles/__idf_esp_hw_support.dir/mspi_timing_tuning/tuning_scheme_impl/mspi_timing_by_flash_delay.c.obj
esp-idf/hal/CMakeFiles/__idf_hal.dir/mmu_hal.c.obj
esp-idf/hal/CMakeFiles/__idf_hal.dir/cache_hal.c.obj
"

rm -rf "$OBJ"; mkdir -p "$OBJ"
: > "$OUT/build_err.log"
fail=0; n=0
cd "$BD" || die "cd $BD"
for obj in $OBJS; do
    base="$(basename "$obj" .c.obj)"
    cmd="$(ninja -t commands "$obj" 2>/dev/null | tail -1)"
    [ -n "$cmd" ] || { echo "  FAIL(採取): $obj"; fail=$((fail+1)); n=$((n+1)); continue; }
    cmd="$(echo "$cmd" | sed "s#-o [^ ]*\.obj#-o $OBJ/$base.o#")"
    eval "$cmd" 2>>"$OUT/build_err.log" || { echo "  FAIL: $base"; fail=$((fail+1)); }
    n=$((n+1))
done

if [ "$fail" -gt 0 ]; then
    echo "[p4-psram-lib] compiled=$n fail=$fail （libpsram.a は更新しない）"
    /usr/bin/grep -E "fatal error|error:" "$OUT/build_err.log" | head -20
    exit 1
fi

"$AR" rcs "$OUT/libpsram.a" "$OBJ"/*.o || die "ar に失敗"

#
#  【検査】「.a ができた」は中身の保証ではない。要求集合が居ることを確かめる。
#
miss=0
for s in esp_psram_impl_enable esp_psram_impl_get_physical_size \
         esp_psram_impl_get_available_size mspi_timing_psram_tuning \
         mmu_hal_map_region mmu_hal_init cache_hal_invalidate_addr; do
    "$NM" "$OUT/libpsram.a" 2>/dev/null | /usr/bin/grep -qE " T $s\$" \
        || { echo "  MISSING SYMBOL: $s" | tee -a "$OUT/build_err.log"; miss=$((miss+1)); }
done

#
#  【検査】flash 側のチューニングが**入っていない**こと。
#  `mspi_timing_flash_tuning` は「空実装」でなければならない（>80MHz なら中身が入る）。
#  空実装は 2 バイト（`ret`）。ここが太っていたら設定を取り違えている。
#
sz="$("$NM" -S "$OUT/libpsram.a" 2>/dev/null | /usr/bin/grep -E " T mspi_timing_flash_tuning\$" | awk '{print $2}')"
if [ "${sz:-}" != "00000002" ]; then
    echo "  NG: mspi_timing_flash_tuning が空実装でない（size=0x${sz:-?}）" | tee -a "$OUT/build_err.log"
    echo "      ＝flash 側のチューニングが有効になっている。XIP 実行中に自分の足元を壊す。" >&2
    miss=$((miss+1))
fi

echo "[p4-psram-lib] compiled=$n fail=0 missing=$miss  $(stat -c%s "$OUT/libpsram.a") bytes"
#
#  **`nm --undefined-only` の生の本数を「シムが埋める本数」と読んではいけない**——
#  書庫の中の別メンバが定義している記号も、参照側メンバでは U として出る。
#  意味のある数は「U の集合 － この .a が定義している集合」である。
#
"$NM" --undefined-only "$OUT/libpsram.a" 2>/dev/null | awk '{print $2}' | sort -u > "$OUT/.u.txt"
"$NM" --defined-only   "$OUT/libpsram.a" 2>/dev/null | awk '{print $3}' | sort -u > "$OUT/.d.txt"
echo "[p4-psram-lib] 外から埋める未定義=$(comm -23 "$OUT/.u.txt" "$OUT/.d.txt" | wc -l)（生の U は $(wc -l < "$OUT/.u.txt")）"
comm -23 "$OUT/.u.txt" "$OUT/.d.txt" > "$OUT/undefined.txt"
rm -f "$OUT/.u.txt" "$OUT/.d.txt"
[ "$miss" -eq 0 ] || exit 1
echo "[p4-psram-lib] OK: $OUT/libpsram.a"
exit 0
