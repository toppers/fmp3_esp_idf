#!/bin/bash
#  P4(RV32) 版: ESP-IDF の esp_eth を libeth.a にビルドする（FreeRTOS シム差し替え込み）。
#  ==================================================================================
#  段E（2026-08-15・Unit PoE-P4 の Ethernet）。
#  機構の移植元: P4 repo `eth_p4_module/eth_os/build_eth_lib.sh`（読み取りのみ）。
#
#  【なぜ「フラグを書き下ろさない」のか（重要・移植元の設計をそのまま採る）】
#  esp_eth のコンパイルには IDF の -I が数十本と -D が多数要る。ここに書き写すと
#  **IDF を上げた瞬間に静かに古くなる**。そこで、既にある fmp_loader の IDF ビルドから
#  `ninja -t commands <obj>` で**実際のコンパイル命令をそのまま採取**し、
#    (1) 先頭に FreeRTOS シムの -I を差し込む（本物の FreeRTOS ヘッダより先に見せる）
#    (2) -o を差し替える
#  の 2 点だけを変えて実行する。フラグは常に IDF と一致する。
#
#  【なぜ FreeRTOS を差し替えるのか】esp_eth は FreeRTOS の型とマクロだけを使う。
#  実体（xQueueCreateMutex 等）は最終リンクで eth_os_fmp3.c の `--wrap` が受ける。
#  シムヘッダ（esp/eth/os/shim_include/freertos/）は型と、マクロが**どの実シンボルへ
#  展開されるか**だけを与える。ここがずれると `--wrap` が空振りする
#  （例: xSemaphoreTake は実際には xQueueSemaphoreTake へ展開される）。
#
#  【なぜ emac_hal.c まで含めるのか】最終リンクでは esp_eth コンポーネントを
#  EXCLUDE_COMPONENTS で外す。すると `CONFIG_ETH_USE_ESP32_EMAC` も落ち、
#  hal コンポーネントの emac_hal.c もビルドされなくなる。よってここで確保しておく。
#
#  出力: esp/lib/eth_esp32p4_espidf/libeth.a
#
#  使い方:  bash esp/eth/build_eth_lib_espidf_esp32p4.sh
#  環境変数: ETH_IDF_BUILD_DIR（採取元の IDF ビルドディレクトリ。既定 fmp_loader/build）
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
HERE="$REPO/esp/eth"
SHIM="$HERE/os/shim_include"
BD="${ETH_IDF_BUILD_DIR:-$REPO/fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_loader/build}"
OUT="$REPO/esp/lib/eth_esp32p4_espidf"
OBJ="$OUT/obj"

die() { echo "[p4-eth-lib] 中止: $*" >&2; exit 1; }

[ -d "$SHIM/freertos" ] || die "FreeRTOS シムが無い: $SHIM/freertos"
[ -f "$BD/build.ninja" ] || die "採取元の IDF ビルドが無い: $BD/build.ninja
  先に fmp_loader を 1 回ビルドすること:
    export IDF_PATH=$REPO/esp-idf IDF_TOOLS_PATH=\$HOME/tools/espressif; . \$IDF_PATH/export.sh
    cd $REPO/fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_loader && idf.py build"
command -v ninja >/dev/null || die "ninja が無い（. esp-idf/export.sh を先に）"

TC_BIN="${P4_RISCV_TOOLCHAIN:-$(ls -d "$HOME"/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin 2>/dev/null | tail -1)}"
[ -n "$TC_BIN" ] && [ -x "$TC_BIN/riscv32-esp-elf-ar" ] || die "riscv32-esp-elf が無い"
export PATH="$TC_BIN:$PATH"
AR=riscv32-esp-elf-ar

#  採取する obj（移植元 build_eth_lib.sh:70-79 と同一集合）
OBJS="
esp-idf/esp_eth/CMakeFiles/__idf_esp_eth.dir/src/esp_eth.c.obj
esp-idf/esp_eth/CMakeFiles/__idf_esp_eth.dir/src/mac/esp_eth_mac_esp.c.obj
esp-idf/esp_eth/CMakeFiles/__idf_esp_eth.dir/src/mac/esp_eth_mac_esp_dma.c.obj
esp-idf/esp_eth/CMakeFiles/__idf_esp_eth.dir/src/mac/esp_eth_mac_esp_gpio.c.obj
esp-idf/esp_eth/CMakeFiles/__idf_esp_eth.dir/src/phy/esp_eth_phy_802_3.c.obj
esp-idf/esp_eth/CMakeFiles/__idf_esp_eth.dir/src/phy/esp_eth_phy_ip101.c.obj
esp-idf/hal/CMakeFiles/__idf_hal.dir/emac_hal.c.obj
"

rm -rf "$OBJ"; mkdir -p "$OBJ"
: > "$OUT/build_err.log"
fail=0; n=0
cd "$BD" || die "cd $BD"
for obj in $OBJS; do
    base="$(basename "$obj" .c.obj)"
    cmd="$(ninja -t commands "$obj" 2>/dev/null | tail -1)"
    [ -n "$cmd" ] || { echo "  FAIL(採取): $obj"; fail=$((fail+1)); n=$((n+1)); continue; }
    #  (1) シムの -I を **先頭の引数として**差し込む（本物の FreeRTOS ヘッダより先に見せる）
    cmd="${cmd/ / -I$SHIM }"
    #  (2) 出力先を差し替える
    cmd="$(echo "$cmd" | sed "s#-o [^ ]*\.obj#-o $OBJ/$base.o#")"
    eval "$cmd" 2>>"$OUT/build_err.log" || { echo "  FAIL: $base"; fail=$((fail+1)); }
    n=$((n+1))
done

if [ "$fail" -gt 0 ]; then
    echo "[p4-eth-lib] compiled=$n fail=$fail （libeth.a は更新しない）"
    /usr/bin/grep -E "fatal error|error:" "$OUT/build_err.log" | head -20
    exit 1
fi

"$AR" rcs "$OUT/libeth.a" "$OBJ"/*.o || die "ar に失敗"

#
#  【検査（移植元 build_eth_lib.sh:133-139 と同じ）】シムが効いていることの実演。
#  esp_eth が **本物の FreeRTOS 名**（xSemaphoreCreateMutex 等の「マクロのままの名前」）を
#  未定義参照として残していたら、シムのマクロ展開が効いていない＝`--wrap` が空振りする。
#  「ビルドが通った」だけでは、この失敗は見えない。
#
BAD="$(riscv32-esp-elf-nm --undefined-only "$OUT/libeth.a" 2>/dev/null \
        | /usr/bin/grep -oE '\b(xSemaphore[A-Za-z]*|vSemaphore[A-Za-z]*)\b' | sort -u)"
if [ -n "$BAD" ]; then
    echo "[p4-eth-lib] NG: シムを通っていない FreeRTOS 記号が残っている:" >&2
    echo "$BAD" | sed 's/^/    /' >&2
    exit 1
fi

echo "[p4-eth-lib] OK: $OUT/libeth.a (compiled=$n fail=0, $(stat -c%s "$OUT/libeth.a") bytes)"
riscv32-esp-elf-nm --undefined-only "$OUT/libeth.a" 2>/dev/null \
    | /usr/bin/grep -oE '\b(xTaskCreatePinnedToCore|vTaskDelay|vTaskDelete|xQueueCreateMutex|xQueueSemaphoreTake|xQueueGenericSend|vQueueDelete|ulTaskGenericNotifyTake|vTaskGenericNotifyGiveFromISR|esp_intr_alloc|esp_intr_enable|esp_intr_free|esp_timer_create|esp_timer_start_periodic|esp_timer_stop|esp_timer_delete)\b' \
    | sort -u | tr '\n' ' ' | sed 's/^/[p4-eth-lib] wrap 対象の未定義: /'
echo ""
exit 0
