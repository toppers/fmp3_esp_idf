#!/bin/bash
#  P4(RV32) 版: ESP-IDF の MIPI-DSI（esp_lcd/dsi ＋ dw_gdma ＋ HAL）を libdsi.a にする。
#  ==========================================================================
#  段v-2 フェーズB（2026-08-16・Tab5 の最小表示）。
#  判定基準は `非公開作業記録/20260816-tab5-display-v2/AC.md` §2-3・§3-2。
#
#  【引く 8 obj と、その根拠（未定義閉包の実測）】
#    esp_lcd/dsi/esp_lcd_mipi_dsi_bus.c   … DSI バス（PHY PLL・レーン）
#    esp_lcd/dsi/esp_lcd_panel_dpi.c      … DPI パネル（FB・DMA・ブリッジ割込み）
#    esp_lcd/dsi/esp_lcd_panel_io_dbi.c   … DCS コマンド送出（パネル初期化列の経路）
#    esp_hw_support/dma/dw_gdma.c         … **落とせない**。`esp_lcd_new_panel_dpi()` が
#                                           無条件に DMA リンクを作り、ブリッジの
#                                           フロー制御が DMA 固定であるため
#    hal/dw_gdma_hal.c / hal/mipi_dsi_hal.c / hal/color_hal.c
#    soc/esp32p4/mipi_dsi_periph.c        … 純データ表（未定義 0）
#    esp_lcd/src/esp_lcd_panel_io.c       … `esp_lcd_panel_io_tx_param()`（DCS 送出の入口）
#    esp_lcd/src/esp_lcd_panel_ops.c      … `esp_lcd_panel_init()`（映像出力の開始）
#  （後ろ 2 本は「実測でリンクが落ちてから足した」——ヘッダを読むだけでは
#    どちらのファイルに入っているか分からない。**足りない集合は
#    リンカに教えてもらう**のが確実である）
#  IDF の .c で閉じようとすると **129 obj** まで膨らむ（段E-seam と同じ爆発）。
#  8 obj に絞ると外から埋める未定義は 41 本で、その大半は
#  ld（peripherals/rom）・libc・既存 p4shim・C-1 シムで既に埋まっている。
#
#  【FreeRTOS は 1 記号もリンクしない】
#  DSI が要求する 6 本（xSemaphoreCreateGenericWithCaps / vSemaphoreDeleteWithCaps /
#  xQueueSemaphoreTake / xQueueGenericSend / xQueueGiveFromISR / vTaskDelay）は
#  `esp/p4disp/dsi_os_fmp3.c` が **素の名前で** FMP3 実装を供給する。
#  eth と違い `--wrap` は要らない（IDF 本体をリンクしないので衝突しない）。
#
#  出力: esp/lib/dsi_esp32p4_espidf/libdsi.a
#
#  使い方:  bash esp/p4disp/build_dsi_lib_espidf_esp32p4.sh
#  環境変数: P4_SUPPLY_BUILD_DIR（採取元。既定 esp/p4supply/build）
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
BD="${P4_SUPPLY_BUILD_DIR:-$REPO/esp/p4supply/build}"
OUT="$REPO/esp/lib/dsi_esp32p4_espidf"
OBJ="$OUT/obj"

die() { echo "[p4-dsi-lib] 中止: $*" >&2; exit 1; }

[ -f "$BD/build.ninja" ] || die "採取元の供給ビルドが無い: $BD/build.ninja
  先に 1 度だけ建てること:
    export IDF_PATH=$REPO/esp-idf IDF_TOOLS_PATH=\$HOME/tools/espressif; . \$IDF_PATH/export.sh
    cd $REPO/esp/p4supply && idf.py build"
command -v ninja >/dev/null || die "ninja が無い（. esp-idf/export.sh を先に）"

#  採取元が「最小構成の前提」を満たしていることを確かめる（fail-closed）。
CFG="$BD/config/sdkconfig.h"
[ -f "$CFG" ] || die "供給ビルドの sdkconfig.h が無い: $CFG"
#  PM が有効だと `esp_pm_lock_create/acquire` が要る（本構成はスタブを置かない）
! /usr/bin/grep -q "^#define CONFIG_PM_ENABLE 1$" "$CFG" \
    || die "採取元が CONFIG_PM_ENABLE=y（esp_pm_lock_create/acquire が要る構成）"

TC_BIN="${P4_RISCV_TOOLCHAIN:-$(ls -d "$HOME"/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin 2>/dev/null | tail -1)}"
[ -n "$TC_BIN" ] && [ -x "$TC_BIN/riscv32-esp-elf-ar" ] || die "riscv32-esp-elf が無い"
export PATH="$TC_BIN:$PATH"
AR=riscv32-esp-elf-ar
NM=riscv32-esp-elf-nm

OBJS="
esp-idf/esp_lcd/CMakeFiles/__idf_esp_lcd.dir/dsi/esp_lcd_mipi_dsi_bus.c.obj
esp-idf/esp_lcd/CMakeFiles/__idf_esp_lcd.dir/dsi/esp_lcd_panel_dpi.c.obj
esp-idf/esp_lcd/CMakeFiles/__idf_esp_lcd.dir/dsi/esp_lcd_panel_io_dbi.c.obj
esp-idf/esp_lcd/CMakeFiles/__idf_esp_lcd.dir/src/esp_lcd_panel_io.c.obj
esp-idf/esp_lcd/CMakeFiles/__idf_esp_lcd.dir/src/esp_lcd_panel_ops.c.obj
esp-idf/esp_hw_support/CMakeFiles/__idf_esp_hw_support.dir/dma/dw_gdma.c.obj
esp-idf/hal/CMakeFiles/__idf_hal.dir/dw_gdma_hal.c.obj
esp-idf/hal/CMakeFiles/__idf_hal.dir/mipi_dsi_hal.c.obj
esp-idf/hal/CMakeFiles/__idf_hal.dir/color_hal.c.obj
esp-idf/soc/CMakeFiles/__idf_soc.dir/esp32p4/mipi_dsi_periph.c.obj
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
    echo "[p4-dsi-lib] compiled=$n fail=$fail （libdsi.a は更新しない）"
    /usr/bin/grep -E "fatal error|error:" "$OUT/build_err.log" | head -20
    exit 1
fi

"$AR" rcs "$OUT/libdsi.a" "$OBJ"/*.o || die "ar に失敗"

miss=0
for s in esp_lcd_new_dsi_bus esp_lcd_new_panel_io_dbi esp_lcd_new_panel_dpi \
         esp_lcd_dpi_panel_set_pattern dw_gdma_new_channel mipi_dsi_hal_init \
         esp_lcd_panel_io_tx_param esp_lcd_panel_init; do
    "$NM" "$OUT/libdsi.a" 2>/dev/null | /usr/bin/grep -qE " T $s\$" \
        || { echo "  MISSING SYMBOL: $s" | tee -a "$OUT/build_err.log"; miss=$((miss+1)); }
done

#  **外から埋める未定義**（生の U ではない。書庫内で解決するものを引く）
"$NM" --undefined-only "$OUT/libdsi.a" 2>/dev/null | awk '{print $2}' | sort -u > "$OUT/.u.txt"
"$NM" --defined-only   "$OUT/libdsi.a" 2>/dev/null | awk '{print $3}' | sort -u > "$OUT/.d.txt"
comm -23 "$OUT/.u.txt" "$OUT/.d.txt" > "$OUT/undefined.txt"
rm -f "$OUT/.u.txt" "$OUT/.d.txt"

echo "[p4-dsi-lib] compiled=$n fail=0 missing=$miss  $(stat -c%s "$OUT/libdsi.a") bytes"
echo "[p4-dsi-lib] 外から埋める未定義=$(wc -l < "$OUT/undefined.txt")（一覧: $OUT/undefined.txt）"
[ "$miss" -eq 0 ] || exit 1
echo "[p4-dsi-lib] OK: $OUT/libdsi.a"
exit 0
