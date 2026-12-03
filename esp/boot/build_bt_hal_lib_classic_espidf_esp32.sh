#!/bin/bash
#
#  LM-D-4（後半・2026-08-08）: BT Classic SPP(W3)側の第一段。archive
#     （branch archive/trb-classic-cfg:wifi/boot/build_bt_hal_lib_classic_espidf_esp32.sh）
#     をパス規約のみ書き換えて復元したもの。CMakeからはまだ呼ばれない
#     （単体実行での検証専用。preset化は別段）。
#
#  無印ESP32(Xtensa LX6) BT Classic(BR/EDR)専用 libbt_hal.a ビルド。
#  build_bt_hal_lib_espidf_esp32.sh(W2/BLE版)のCLASSIC_BT派生。
#
#  W2版との唯一の差：-I の先頭に esp/bt/classic/sdkconfig_override を
#   追加し、sdkconfig.h を CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY(BLE_ONLYは外す)
#   ＋CONFIG_BT_CLASSIC_ENABLED/CONFIG_BT_SPP_ENABLED で上書きする
#   （sdkconfig_override/sdkconfig.h参照）。これによりbt.c(controller/esp32)
#   のpatch_apply()がBR/EDR用パッチ(config_bt_funcs_reset)を適用するように
#   なる。他は同一（bt.c/hli_api.c/hli_vectors.Sの原本をそのままコンパイル）。
#  出力：esp/lib/bt_esp32_classic_espidf/libbt_hal.a（W2版esp/lib/bt_esp32_espidf/は不変）。
set -u
#  REPO は台本自身の位置から解決する（$HOME ハードコード廃止・PREFIX_MAP同梱）。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
build_guard_init "bt_hal (LX6, BT Classic/BR-EDR, ESP-IDF supply)"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"   # target/arch は fmp3/ 集約後 port 側
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
CTRL="$ESPIDF/components/bt/controller/esp32"
OUT="$REPO/esp/lib/bt_esp32_classic_espidf"; OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc; AR=xtensa-esp32-elf-ar
require_toolchain "$CC" "$AR"
INC="-I$REPO/esp/bt/classic/sdkconfig_override $(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_bt_incflags_esp32_espidf.txt")"
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
DEFS="-DCONFIG_ESP_COEX_ENABLED -DCONFIG_BT_ENABLED ${EXTRA_OFLAGS:-}"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $FMP3_INC $INC $DEFS"

mkdir -p "$OBJ"
rm -f "$OUT/libbt_hal.a" "$OBJ"/bt_*.o
: > "$OUT/build_err.log"; fail=0; n=0
comp_c() { "$CC" $CFLAGS "$CTRL/$1.c" -o "$OBJ/bt_$1.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1.c"; fail=$((fail+1)); }; n=$((n+1)); }
comp_s() { "$CC" -c -mlongcalls $FMP3_INC $INC $DEFS "$CTRL/$1.S" -o "$OBJ/bt_$1.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1.S"; fail=$((fail+1)); }; n=$((n+1)); }
for s in bt hli_api; do comp_c "$s"; done
comp_s hli_vectors

"$AR" rcs "$OUT/libbt_hal.a" "$OBJ"/bt_*.o
echo "compiled=$n fail=$fail  libbt_hal.a: $(ls -la "$OUT/libbt_hal.a" 2>/dev/null | awk '{print $5}')"
[ "$fail" -gt 0 ] && grep -E "fatal error|error:|Error" "$OUT/build_err.log" | head -12
# LX7 FPU load/store(salt/saltu/lsi/ssi)混入検査（無印で不正命令）
SALT=$(objdump_count "$(dirname "$(command -v $CC)")/xtensa-esp32-elf-objdump" "$OUT/libbt_hal.a" "\t(salt|saltu)\b")
LSI=$(objdump_count "$(dirname "$(command -v $CC)")/xtensa-esp32-elf-objdump" "$OUT/libbt_hal.a" "\t(lsi|ssi|lsx|ssx)\b")
echo "libbt_hal(classic) salt/saltu=$SALT (0が必須)  lsi/ssi=$LSI (FPUはTA_FPUで対処)"
# CLASSIC_BT分岐が実際に有効化されているか（config_bt_funcs_resetがpatch_applyから
# 参照されている＝BLE_ONLYでは無い証拠）を軽く確認
CBR=$("$(dirname "$(command -v $CC)")/xtensa-esp32-elf-nm" "$OBJ/bt_bt.o" 2>/dev/null | grep -c "config_bt_funcs_reset")
echo "config_bt_funcs_reset refs in bt_bt.o: $CBR (BLE_ONLYのままだと呼ばれない関数なのでシンボル自体は残るが、objdumpでpatch_apply内呼出しを別途確認すること)"

# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$fail" "$OUT/build_err.log"
require_file "$OUT/libbt_hal.a" "libbt_hal.a 生成"
build_success "OK: libbt_hal.a classic (compiled=$n fail=$fail, salt/saltu=$SALT lsi/ssi=$LSI)"
