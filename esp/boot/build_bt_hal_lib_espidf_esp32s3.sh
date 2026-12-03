#!/bin/bash
#  S3(LX7)版: BTコントローラ・グルーを、esp-idf submodule 供給のヘッダ
#  (build_bt_incflags_esp32s3_espidf.txt)でコンパイルし libbt_hal.a にする。
#  build_bt_hal_lib.sh($HAL incflags版)のESPIDF供給派生。
#
#  ソース元(重要・2026-07-16 実測での方針転換): 当初 esp-idf submodule 自身の
#  port/esp32s3/{rtc_clk,rtc_time,rtc_init}.c・esp_hw_support/regi2c_ctrl.c を直接
#  コンパイルする案を試したが(コンパイルは通る)、実機でesp_bt_controller_enable()内
#  (btdm_controller_enable、blob内部)がidle_loopのままハング(JTAG実測、btController
#  タスクが復帰しない)。$HAL供給(vendored esp/bt/hal/*.c、実機実証済み)のRTC較正
#  ロジックを保持する方が安全と判断し、**vendored版に戻し、$ESPIDF(v5.5.4)ヘッダとの
#  シンボル差分のみ最小パッチ**(ESP_HW_LOG_ATTR_TAG系マクロ・REGI2C_LL_ANA_CALI_*
#  リネーム・timg_ll.h/rtc_timer_ll.h不在対応、いずれも各.c内で
#  #if defined(TOPPERS_ESPIDF_WIFI_BLOB)ガード、$HAL版ビルドは非回帰)で対処する。
#  bt.c は元々 TOPPERS_S3_BT_VHCI_DIAG 計装(ローカル追加)含む vendored のみ。
set -u
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
#  成否判定を fail-closed 化（2026-07-18・欠陥A「反転」修正）。旧末尾 `[ "$fail" -gt 0 ]
#   && … | head` は fail=0(成功)で rc=1・fail>0(失敗)で rc=0 と反転していた。build_check.sh を
#   冒頭で1回だけ source し、末尾 require_zero_fail/require_file/build_success で統一。
. "$REPO/esp/boot/build_check.sh"
build_guard_init "bt_hal (S3, ESP-IDF supply)"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"   # target/arch は fmp3/ 集約後 port 側
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
HWSUP="$ESPIDF/components/esp_hw_support"
OUT="$REPO/esp/lib/bt_esp32s3_espidf"; OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32s3-elf-gcc; AR=xtensa-esp32s3-elf-ar
#  2026-08-04: ツールが実際に起動できることを先に確かめる
#  （build_check.sh の require_toolchain 冒頭コメント参照）。
#  ce3e236 は sdspi/i2s/psram/mbedtls と LX6 の bt_hal には入れたが、
#    **本スクリプト（S3 の bt_hal）には入っていなかった**ので、ここで揃える。
require_toolchain "$CC" "$AR"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_bt_incflags_esp32s3_espidf.txt")
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32s3_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32s3 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $FMP3_INC $INC -DTOPPERS_ESPIDF_SUPPLY -DTOPPERS_ESPIDF_WIFI_BLOB ${EXTRA_OFLAGS:-}"

mkdir -p "$OBJ"
: > "$OUT/build_err.log"; fail=0; n=0
comp() { "$CC" $CFLAGS "$1" -o "$OBJ/bt_$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
for s in bt esp_clk rtc_clk regi2c_ctrl rtc_time rtc_init; do comp "$REPO/esp/bt/hal/$s.c" "$s"; done

"$AR" rcs "$OUT/libbt_hal.a" "$OBJ"/bt_*.o 2>/dev/null
echo "compiled=$n fail=$fail  libbt_hal.a: $(ls -la "$OUT/libbt_hal.a" 2>/dev/null | awk '{print $5}')"

# ------------------------------------------------------------------------
#  キューの写像先の確認（2026-08-04・H4 と同型の事故の予防・fail-closed）
# ------------------------------------------------------------------------
#  bt.c の osi_funcs は `queue_recv_from_isr_wrapper`（:1073）で
#  `xQueueReceiveFromISR()` を呼ぶ＝**blob の ISR がキューを受信する**。
#  `esp/shim/esp_shim.c` の DTQ 実装（`esp_shim_queue_*`）は `trcv_dtq`/`prcv_dtq`＝
#  **タスク文脈専用**なので ISR からは必ず失敗し、それが「空」と区別できない
#  （H4 と同型。`非公開作業記録/20260803-lx6-sd-h4/RESULT.md`）。
#  ⇒ 本 .a が **ISR 安全なリング（`esp_shim_ring_*`）**を参照していることを確かめる。
#  同じ検査は `cmake/a1_libmap_audit.sh` が**リンクのたび**にも走る
#    （こちらは「作り直したとき」しか走らないため。古い .a の使い回しはあちらが捕まえる）。
_u="$(xtensa-esp32s3-elf-nm "$OUT/libbt_hal.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u)"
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
build_success "OK: libbt_hal.a (compiled=$n fail=$fail)"
