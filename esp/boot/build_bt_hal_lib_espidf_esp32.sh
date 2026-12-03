#!/bin/bash
#  無印ESP32(Xtensa LX6)版 BTコントローラ・グルー(bt.c/hli_api.c/hli_vectors.S)を
#  libbt_hal.a にビルドする。build_bt_hal_lib.sh(S3)のLX6派生。
#
#  S3との最大の差：コントローラ・グルーの実体が別ものである。
#   - S3(c3-family)  : esp/bt/hal/bt.c（TOPPERSローカル改修版）
#   - 無印ESP32(esp32): bt/controller/esp32/{bt.c, hli_api.c, hli_vectors.S}
#     （BR/EDR+BLEデュアルモード。高レベル割込み hli を伴う esp32 固有アーキ）
#  無印用は HAL の esp32 コントローラ原本を直接コンパイルし（read-only 尊重）、
#  -ffunction-sections/-fdata-sections で分離、XIPリンクの --gc-sections で未使用
#  (BR/EDRやrtc深依存)を刈る。出力は esp/lib/bt_esp32/libbt_hal.a（S3の
#  esp/lib/bt は不変＝S3非退行）。
set -u
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
#  成否判定を fail-closed 化する（build_check.sh 冒頭の設計コメント参照）。
#  従来この lib 系スクリプトは末尾が objdump の echo で終わっており、何件コンパイルに
#  失敗しても・.a が1つもできなくても exit 0（呼び出し元へ失敗が伝わらない「常に成功」
#  欠陥）だった。build_guard_init で「build_success を通らない終了は非0」を構造的に保証する。
#  build_check.sh は再 source すると _BUILD_GUARD_ACTIVE 等が 0 に戻り build_success が
#    exit 91 になるため、必ず「冒頭で1回だけ」source する（後段の objdump_count もこれで定義）。
. "$REPO/esp/boot/build_check.sh"
build_guard_init "bt_hal (LX6, ESP-IDF supply)"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"   # target/arch は fmp3/ 集約後 port 側
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
CTRL="$ESPIDF/components/bt/controller/esp32"
OUT="$REPO/esp/lib/bt_esp32_espidf"; OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc; AR=xtensa-esp32-elf-ar
#  2026-08-04: 後段の `rm -f "$OUT/libbt_hal.a" ...` は無条件実行（コンパイル成否を
#  見ない）ため、rm より前にツールが実際に起動できることを確かめる
#  （build_check.sh の require_toolchain 冒頭コメント参照）。
require_toolchain "$CC" "$AR"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_bt_incflags_esp32_espidf.txt")
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
#  CONFIG_ESP_COEX_ENABLED：esp32 bt.c は coex include を #ifdef で括るが coex_func_cb_t を
#   osi_funcs 内で無条件使用するため必須（probe で確認済み）。CONFIG_BT_ENABLED も付与。
DEFS="-DCONFIG_ESP_COEX_ENABLED -DCONFIG_BT_ENABLED ${EXTRA_OFLAGS:-}"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $FMP3_INC $INC $DEFS"

mkdir -p "$OBJ"
#  書庫と中間 .o は毎回作り直す（build_sdspi_lib_espidf_esp32s3.sh と同じ理由）。
#  `ar rcs` は**追加／置換**であって作り直しではないため、ソース一覧から外したファイルの
#  .o が $OBJ に残り、毎回 glob で拾われて書庫に居座り続ける。
#  $OBJ は本スクリプト専用（$OUT=esp/lib/bt_esp32_espidf）なので prefix を絞る必要は無いが、
#  ar に渡す glob（bt_*.o）と対にしておく。
rm -f "$OUT/libbt_hal.a" "$OBJ"/bt_*.o
: > "$OUT/build_err.log"; fail=0; n=0
comp_c() { "$CC" $CFLAGS "$CTRL/$1.c" -o "$OBJ/bt_$1.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1.c"; fail=$((fail+1)); }; n=$((n+1)); }
comp_s() { "$CC" -c -mlongcalls $FMP3_INC $INC $DEFS "$CTRL/$1.S" -o "$OBJ/bt_$1.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1.S"; fail=$((fail+1)); }; n=$((n+1)); }
for s in bt hli_api; do comp_c "$s"; done
comp_s hli_vectors

#  ar の 2>/dev/null は外した。.o が1つも無い等の ar 自身の失敗まで隠していたため。
"$AR" rcs "$OUT/libbt_hal.a" "$OBJ"/bt_*.o
echo "compiled=$n fail=$fail  libbt_hal.a: $(ls -la "$OUT/libbt_hal.a" 2>/dev/null | awk '{print $5}')"
[ "$fail" -gt 0 ] && grep -E "fatal error|error:|Error" "$OUT/build_err.log" | head -12
# LX7 FPU load/store(salt/saltu/lsi/ssi)混入検査（無印で不正命令）
# build_check.sh は冒頭で source 済み（objdump_count もそこで定義）。再 source しない。
SALT=$(objdump_count "$(dirname "$(command -v $CC)")/xtensa-esp32-elf-objdump" "$OUT/libbt_hal.a" "\t(salt|saltu)\b")
LSI=$(objdump_count "$(dirname "$(command -v $CC)")/xtensa-esp32-elf-objdump" "$OUT/libbt_hal.a" "\t(lsi|ssi|lsx|ssx)\b")
echo "libbt_hal salt/saltu=$SALT (0が必須)  lsi/ssi=$LSI (FPUはTA_FPUで対処)"

# ------------------------------------------------------------------------
#  キューの写像先の確認（2026-08-04・H4 と同型の事故の予防・fail-closed）
# ------------------------------------------------------------------------
#  根拠と設計は build_bt_hal_lib_espidf_esp32s3.sh の同節および
#  `非公開作業記録/20260804-bthal-ring/DESIGN.md` を参照（S3 と同一の規則）。
#  LX6 の libbt_hal.a は現状どの preset にもリンクされない（lx6-ble preset が無い）が、
#    **作り直すなら S3 と同じ規則を満たしていること**を確かめる。
_u="$(xtensa-esp32-elf-nm "$OUT/libbt_hal.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u)"
_bad=0
if ! echo "$_u" | grep -q '^esp_shim_ring_recv$'; then
	echo "  写像先が違う: esp_shim_ring_recv への未定義参照が無い"
	_bad=1
fi
if echo "$_u" | grep -q '^esp_shim_queue_'; then
	echo "  写像先が違う: esp_shim_queue_* を参照している（ISR から受信できない）"
	echo "$_u" | grep '^esp_shim_queue_' | sed 's/^/    /'
	_bad=1
fi
[ "$_bad" -eq 0 ] && echo "キューの写像先 OK（esp_shim_ring_* ＝ ISR 安全なリング）"

# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$_bad" "$OUT/build_err.log"
require_zero_fail "$fail" "$OUT/build_err.log"
require_file "$OUT/libbt_hal.a" "libbt_hal.a 生成"
build_success "OK: libbt_hal.a (compiled=$n fail=$fail, salt/saltu=$SALT lsi/ssi=$LSI)"
