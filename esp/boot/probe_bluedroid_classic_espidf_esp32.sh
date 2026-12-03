#!/bin/bash
#
#  LM-D-4（後半・2026-08-08）: BT Classic SPP(W3)側の第一段。archive
#     （branch archive/trb-classic-cfg:wifi/boot/probe_bluedroid_classic_espidf_esp32.sh）
#     をパス規約のみ書き換えて復元したもの。CMakeからはまだ呼ばれない
#     （単体実行での検証専用。preset化は別段）。
#
#  W3(BT Classic/SPP)②の静的プローブ：BlueDroidホスト（CLASSIC_BT+SPP向け
#  ソースセット、bt/CMakeLists.txtから抽出・A2DP/AVRC/HFP/HID/PBA/OBEX/
#  BLE専用ファイルを除外）を無印ESP32(LX6)ターゲットでコンパイルし、
#  コンパイルエラー・不足osiプリミティブ（未解決シンボル）を棚卸しする。
#  実機を必要としない静的作業（リンク完走・esp_bluedroid_init/enable実機
#  確認には至っていない前段階のプローブ）。
set -u
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc

BTROOT="$ESPIDF/components/bt/host/bluedroid"
#  ソース一覧は esp/boot/bluedroid_srcs_classic.txt（git管理、107ファイル）。
#  archive時点のスクリプトのコメントは「136ファイル版」と書いていたが、
#  現行リポジトリの bluedroid_srcs_classic.txt は107ファイル——archive後の
#  どこかのセッションでさらに刈られたと見られる（本段では未確認、実害は無い。
#  本スクリプトは常にSRCLISTの中身をそのまま読むだけなので数の食い違いは
#  動作に影響しない）。
SRCLIST="${SRCLIST:-$REPO/esp/boot/bluedroid_srcs_classic.txt}"

TOOLDIR="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf | tail -1)"

BLUEDROID_INC="-I$BTROOT/bta/include -I$BTROOT/bta/ar/include -I$BTROOT/bta/dm/include \
-I$BTROOT/bta/gatt/include -I$BTROOT/bta/jv/include -I$BTROOT/bta/sdp/include \
-I$BTROOT/bta/sys/include -I$BTROOT/device/include -I$BTROOT/hci/include \
-I$BTROOT/btc/profile/esp/include -I$BTROOT/btc/profile/std/include -I$BTROOT/btc/include \
-I$BTROOT/stack/btm/include -I$BTROOT/stack/gap/include -I$BTROOT/stack/gatt/include \
-I$BTROOT/stack/l2cap/include -I$BTROOT/stack/sdp/include -I$BTROOT/stack/smp/include \
-I$BTROOT/stack/rfcomm/include -I$BTROOT/stack/obex/include -I$BTROOT/stack/goep/include \
-I$BTROOT/stack/include -I$BTROOT/common/include -I$BTROOT/config/include -I$BTROOT/api/include \
-I$BTROOT/api/include/api \
-I$ESPIDF/components/bt/common/osi/include -I$ESPIDF/components/bt/common/btc/include \
-I$ESPIDF/components/bt/common/btc/profile/esp/include \
-I$ESPIDF/components/bt/common/btc/profile/esp/blufi/include \
-I$ESPIDF/components/bt/common/api/include/api \
-I$ESPIDF/components/bt/common/hci_log/include \
-I$ESPIDF/components/esp_common/include \
-I$TOOLDIR/picolibc/include"

BASE_INC="$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_bt_incflags_esp32_espidf.txt")"
CLASSIC_OVERRIDE_INC="-I$REPO/esp/bt/classic/sdkconfig_override"
#  btc_spp.cの`#include <sys/errno.h>`がpicolibc本体のTLS版errno宣言に
#  解決されリンク時「TLS reference mismatches non-TLS definition」で失敗
#  する問題への対策（esp/bt/classic/libc_override/sys/errno.h冒頭コメント
#  参照）。CFLAGSの最優先位置（他の-Iより前）に置くこと。
LIBC_OVERRIDE_INC="-I$REPO/esp/bt/classic/libc_override"

FMP3_INC="-I$FMP3/include \
-I$FMP3_PORT/target/esp32_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32 \
-I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel \
-I$REPO/esp/shim -I$REPO/esp/bt"

DEFS="-DCONFIG_ESP_COEX_ENABLED -DCONFIG_BT_ENABLED -DCONFIG_BT_BLUEDROID_ENABLED=1 \
-DTOPPERS_LX6_PROCEED_TO_KERNEL -DNVS_NS_NAME_MAX_SIZE=16 -DTOPPERS_ESPIDF_SUPPLY"

#  実ESP-IDFではesp_common/include/esp_bit_defs.h（BIT()等）はCMakeの
#  コンポーネント公開includeとして全コンポーネントへ暗黙に見える
#  （明示#include不要のambientヘッダ）。本ポートはgccを直接叩くため、
#  -includeで同じ効果を再現する（btc_main.cがBIT()を無#include使用）。
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP \
-include esp_bit_defs.h \
$LIBC_OVERRIDE_INC $CLASSIC_OVERRIDE_INC $FMP3_INC $BLUEDROID_INC $BASE_INC $DEFS"

OUT="$REPO/build/bluedroid_classic_probe_espidf"; OBJ="$OUT/obj"
rm -rf "$OUT"; mkdir -p "$OBJ"
ERRLOG="$OUT/compile_errors.log"; : > "$ERRLOG"
OKLOG="$OUT/compile_ok.log"; : > "$OKLOG"
n=0; ok=0; fail=0

while IFS= read -r relpath; do
    [ -z "$relpath" ] && continue
    case "$relpath" in \#*) continue ;; esac
    src="$ESPIDF/components/bt/$relpath"
    base="$(basename "$relpath" .c)"
    n=$((n+1))
    if [ ! -f "$src" ]; then
        echo "MISSING SRC: $relpath" >> "$ERRLOG"
        fail=$((fail+1))
        continue
    fi
    if "$CC" $CFLAGS "$src" -o "$OBJ/$base.o" 2>>"$ERRLOG"; then
        ok=$((ok+1))
        echo "$relpath" >> "$OKLOG"
    else
        fail=$((fail+1))
        echo "=== FAIL: $relpath ===" >> "$ERRLOG"
    fi
done < "$SRCLIST"

echo "total=$n ok=$ok fail=$fail"
echo "--- first fatal error per failing file (compile errors log tail) ---"
grep -E "fatal error:|error:" "$ERRLOG" | sed -E 's/^.*(fatal error:|error:)/\1/' | sort | uniq -c | sort -rn | head -30

#  SRCLIST棚卸しで残った「BLE専用残置参照だがSMP_INCLUDED経由でリンクは
#  要求される」3シンボル（btc_storage_get_num_ble_bond_devices/
#  smp_get_state/SMP_PairCancel）の最小スタブ（esp/bt/classic/
#  bluedroid_glue.c、詳細は同ファイル冒頭コメント参照）も同じCFLAGSで
#  ここでコンパイルする。
GLUE_SRC="$REPO/esp/bt/classic/bluedroid_glue.c"
if [ -f "$GLUE_SRC" ]; then
    if "$CC" $CFLAGS "$GLUE_SRC" -o "$OBJ/bluedroid_glue.o" 2>>"$ERRLOG"; then
        echo "bluedroid_glue.c: ok"
        echo "../../esp/bt/classic/bluedroid_glue.c" >> "$OKLOG"
    else
        echo "bluedroid_glue.c: FAIL (see $ERRLOG)"
    fi
fi

#  W3④（SPP本体）：btc_spp.c（SRCLIST経由で本スクリプトが既にコンパイル
#  済み）が要求する freertos/ringbuf.h（RINGBUF_TYPE_BYTEBUF）の最小実装。
#  同じCFLAGSでここに追加コンパイルし、同じOBJDIRへ出力する。
RINGBUF_SRC="$REPO/esp/bt/classic/ringbuf_shim.c"
if [ -f "$RINGBUF_SRC" ]; then
    if "$CC" $CFLAGS "$RINGBUF_SRC" -o "$OBJ/ringbuf_shim.o" 2>>"$ERRLOG"; then
        echo "ringbuf_shim.c: ok"
        echo "../../esp/bt/classic/ringbuf_shim.c" >> "$OKLOG"
    else
        echo "ringbuf_shim.c: FAIL (see $ERRLOG)"
    fi
fi

echo "--- obj count in $OBJ ---"
ls "$OBJ" | wc -l
