#!/bin/bash
#  S3(LX7)版: ESP-IDF の I2S ドライバ（components/esp_driver_i2s）を
#  esp-idf submodule 供給のヘッダでコンパイルし libi2s.a にする。
#
#  なぜこれが要るか（目標「S3Core の周辺回路を FMP3 ベースで使用可能とする」）:
#  M5Unified の Speaker/Mic（AW88298 / ES7210）は **新 I2S チャネル API 8 個**を参照する。
#  実測で確定した要求集合（`非公開作業記録/20260725-audio-estimate/README.md` §6-2）:
#    i2s_new_channel / i2s_del_channel / i2s_channel_{enable,disable,read,write}
#    i2s_channel_init_std_mode / i2s_channel_init_pdm_rx_mode
#  自前実装ではなく **IDF のドライバを持ってくる**方針（前例 4 本と同じ流儀:
#  build_{wpa_libs,mbedtls_tls,lwip_lib,bt_hal_lib}_espidf_esp32s3.sh）。
#  「M5 が持っていない物を新規開発する」のは利用率を上げる目的に反する。
#
#  コンパイルを通すために必要だったもの（すべて実測で 1 つずつ判明させた）:
#   1. `m5/compat`（FreeRTOS 互換層）と `esp/shim` と FMP3 の include
#   2. `esp_hw_support/dma/include`（`esp_private/gdma.h`）
#   3. `freertos/idf_additions.h` の**互換版**（`m5/compat/freertos/idf_additions.h`）
#      IDF 版は `freertos/stream_buffer.h` 経由で **IDF の FreeRTOS カーネル本体**を
#      引き込み、我々の互換層と衝突する。i2s が実際に使うのは **5 本だけ**（実測）:
#      xQueueCreateWithCaps / vQueueDeleteWithCaps /
#      xSemaphoreCreateBinaryWithCaps / xSemaphoreCreateMutexWithCaps / vSemaphoreDeleteWithCaps
#   4. `-include esp_intr_alloc.h`（`i2s_private.h` が `intr_handle_t` を使うのに
#      自分では include していない＝IDF ビルドでは推移的に入っていた）
#   5. `-include esp_heap_caps.h`（`heap_caps_aligned_calloc` が暗黙宣言になる）
#   6. `MALLOC_CAP_*` の -D（IDF の Kconfig 由来。BLE 側 incflags も同じ流儀で与えている）
#   7. `__containerof`（`gdma.c` が使うが自分では include していない）
#      ⇒ `esp/shim/m5_idf_containerof.h` で「無ければ定義する」形にした。
#      newlib の `sys/cdefs.h` にもあるが feature マクロ次第なので依存しない。
#
#  **これはコンパイルまで**である。リンクで何が足りないかは別に測ること
#  （「コンパイルが通る」を「足りている」と読む誤りを本プロジェクトは既に踏んでいる）。
set -u
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
#  これ以降は「既定で失敗」。build_success を通らずに終わったら非 0 で落ちる
#  （EXIT トラップ）。これを忘れて最初の実行が rc=91 で落ち、ガードが自分の
#  手落ちを捕まえた。fail-closed が設計どおり働いた例として記録する。
build_guard_init

ESPIDF="${ESPIDF:-$REPO/esp-idf}"
I2SDIR="$ESPIDF/components/esp_driver_i2s"
FMP3="$REPO/fmp3/fmp3_core"; FMP3_PORT="$REPO/fmp3"
OUT="$REPO/esp/lib/i2s_esp32s3_espidf"; OBJ="$OUT/obj"

export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32s3-elf-gcc; AR=xtensa-esp32s3-elf-ar
#  2026-08-04: mkdir/コンパイル/ar（$OBJ・$OUT を上書きしうる）より前にツールが
#  実際に起動できることを確かめる（build_check.sh の require_toolchain 冒頭コメント参照）。
require_toolchain "$CC" "$AR"
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32s3_devkitc_gcc \
-I$FMP3_PORT/arch/xtensa_gcc/esp32s3 -I$FMP3_PORT/arch/xtensa_gcc/common \
-I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32s3_espidf.txt")
#  i2s 固有の追加 include（上のコメント 1〜2 に対応）
I2S_INC="-I$REPO/m5/compat -I$REPO/esp/shim \
-I$I2SDIR/include -I$ESPIDF/components/esp_driver_gpio/include \
-I$ESPIDF/components/esp_ringbuf/include \
-I$ESPIDF/components/esp_hw_support/dma/include \
-I$ESPIDF/components/esp_hw_support/port/include"
#  MALLOC_CAP_* は IDF の Kconfig 由来なので -D で与える（コメント 6）
CAPS="-DMALLOC_CAP_8BIT=4 -DMALLOC_CAP_DMA=8 -DMALLOC_CAP_INTERNAL=2048 -DMALLOC_CAP_DEFAULT=4096"
#  推移的 include に頼っていたヘッダを強制 include（コメント 4〜5）
#  7. `__containerof`（gdma.c が使うが自分では include していない。実測で判明）
FORCE="-include esp_intr_alloc.h -include esp_heap_caps.h -include $REPO/esp/shim/m5_idf_containerof.h"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP \
$FMP3_INC $I2S_INC $INC $CAPS $FORCE -DTOPPERS_ESPIDF_SUPPLY ${EXTRA_OFLAGS:-}"

mkdir -p "$OBJ"
: > "$OUT/build_err.log"
n=0; fail=0

comp() {	# $1=ソース $2=オブジェクト名
	if $CC $CFLAGS "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log"; then
		n=$((n+1))
	else
		fail=$((fail+1))
		echo "  FAIL: $1" | tee -a "$OUT/build_err.log"
	fi
}

echo "=== esp_driver_i2s (S3, ESPIDF) ==="
#  S3 で要るのはこの 5 本（`esp_driver_i2s/CMakeLists.txt` の CONFIG_SOC_I2S_* 分岐に対応）。
#  lp_i2s_*.c は LP コア用で S3 には無い。etm も要求集合に出ていないので入れない。
for f in i2s_common i2s_std i2s_pdm i2s_tdm i2s_platform; do
	comp "$I2SDIR/$f.c" "i2s_$f"
done

#
#  ドライバが依存する側も同じライブラリへ入れる（**リンクの実測で判明**した群）。
#  実測手順: libi2s.a を m5 ビルドへ繋ぎ `A1_M5_AUDIO_PROBE=ON` でリンクして
#  `undefined reference` を数えた（`非公開作業記録/20260725-audio-estimate/README.md` §9）。
#  推定で足したのではない。**足りないと言われたものだけを足している。**
#
echo "=== 依存（HAL / SoC / GDMA / GPIO / clk_tree）==="
#  i2s_hal_* と i2s_periph_signal
comp "$ESPIDF/components/hal/i2s_hal.c"                       "i2s_dep_hal"
comp "$ESPIDF/components/soc/esp32s3/i2s_periph.c"            "i2s_dep_periph"
#  gdma_*（i2s は GDMA でデータを運ぶ）
comp "$ESPIDF/components/esp_hw_support/dma/gdma.c"           "i2s_dep_gdma"
#  esp_clk_tree_src_get_freq_hz（I2S のクロック源の周波数取得）
comp "$ESPIDF/components/esp_hw_support/port/esp32s3/esp_clk_tree.c" "i2s_dep_clktree"
#  esp_gpio_reserve / esp_gpio_revoke
comp "$ESPIDF/components/esp_hw_support/esp_gpio_reserve.c"   "i2s_dep_gpiores"
#  gpio_func_sel / gpio_input_enable
comp "$ESPIDF/components/esp_driver_gpio/src/gpio.c"          "i2s_dep_gpio"

#  2 巡目のリンク実測で判明した群（gdma / clk の HAL 層）。
#  S3 の GDMA は AHB v1（`gdma_hal_ahb_v1.c`）。v2 は別世代のチップ用。
comp "$ESPIDF/components/hal/gdma_hal_ahb_v1.c"               "i2s_dep_gdmahal_ahb"
comp "$ESPIDF/components/hal/gdma_hal_top.c"                  "i2s_dep_gdmahal_top"
comp "$ESPIDF/components/soc/esp32s3/gdma_periph.c"           "i2s_dep_gdmaperiph"
comp "$ESPIDF/components/hal/esp32s3/clk_tree_hal.c"          "i2s_dep_clktreehal"
comp "$ESPIDF/components/hal/hal_utils.c"                     "i2s_dep_halutils"
comp "$ESPIDF/components/esp_hw_support/port/esp_clk_tree_common.c" "i2s_dep_clktreecommon"

"$AR" rcs "$OUT/libi2s.a" "$OBJ"/i2s_*.o 2>/dev/null
echo "compiled=$n fail=$fail  libi2s.a: $(ls -la "$OUT/libi2s.a" 2>/dev/null | awk '{print $5}')"

#  要求集合（8 シンボル）が本当に入っているかを**ここで確かめる**。
#  「libi2s.a ができた」だけでは足りない（生成物の存在は中身の保証ではない）。
miss=0
for s in i2s_new_channel i2s_del_channel i2s_channel_enable i2s_channel_disable \
         i2s_channel_read i2s_channel_write i2s_channel_init_std_mode \
         i2s_channel_init_pdm_rx_mode; do
	if ! xtensa-esp32s3-elf-nm "$OUT/libi2s.a" 2>/dev/null | grep -qE " T $s\$"; then
		echo "  MISSING SYMBOL: $s" | tee -a "$OUT/build_err.log"
		miss=$((miss+1))
	fi
done
echo "要求 8 シンボルのうち欠落=$miss"

# ------------------------------------------------------------------------
#  キューの写像先の確認（2026-08-03・H4 と同型の事故の予防・fail-closed）
# ------------------------------------------------------------------------
#  I2S の ISR は「キューが満杯なら `xQueueReceiveFromISR` で 1 つ捨ててから送る」
#  という書き方をしている（`esp-idf/components/esp_driver_i2s/i2s_common.c:639,679,724,769`）。
#  ⇒ **ISR 文脈で受信できないキュー実装だと、捨てられず、続く送信も失敗し、標本が落ちる。**
#  `esp/shim/esp_shim.c` の DTQ 実装は `trcv_dtq`/`prcv_dtq`＝**タスク文脈専用**なので
#  ISR からは必ず失敗する（SD で実際に踏んだ。`非公開作業記録/20260803-lx6-sd-h4/RESULT.md`）。
#  ⇒ 本 .a が **ISR 安全なリングバッファ（`m5_que_*`）**を参照していることを確かめる。
#
#  2026-08-15（BL-G-3 段2・リング一本化）: 要求する記号を `m5_que_recv` から
#  `esp_shim_ring_recv` へ更新した。写像先が `m5/compat/freertos/queue.h` で
#  `m5_que_*` -> `esp_shim_ring_*` へ移り、`m5_que_*` の実装そのものが
#  `m5/shim/m5_kernel_shim.c` から撤去されたため。**禁止側は 2 つになった**:
#    - `esp_shim_queue_*`  … DTQ 実体（ISR から受信できない＝H4 の再来）
#    - `m5_que_*`          … 撤去済み（古い .a の使い回しをここで捕まえる。
#                            リンク時にも未定義参照で落ちるが、原因が
#                            分かる場所で落とす方が速い）
_u="$(xtensa-esp32s3-elf-nm "$OUT/libi2s.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u)"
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
if echo "$_u" | grep -q '^m5_que_'; then
	echo "  写像先が違う: m5_que_* を参照している（2026-08-15 に撤去済みの旧実装）"
	echo "$_u" | grep '^m5_que_' | sed 's/^/    /'; _bad=1
fi
[ "$_bad" -eq 0 ] && echo "キューの写像先 OK（esp_shim_ring_* ＝ ISR 安全なシム所有リング）"

# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$_bad" "$OUT/build_err.log"
require_zero_fail "$fail" "$OUT/build_err.log"
require_zero_fail "$miss" "$OUT/build_err.log"
require_file "$OUT/libi2s.a" "libi2s.a 生成"
build_success "OK: libi2s.a (compiled=$n fail=$fail missing=$miss)"
