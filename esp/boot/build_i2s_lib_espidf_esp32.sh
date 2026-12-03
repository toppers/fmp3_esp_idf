#!/bin/bash
#  LX6(無印ESP32)版: ESP-IDF の I2S ドライバ（components/esp_driver_i2s）を
#  esp-idf submodule 供給のヘッダでコンパイルし libi2s.a にする。
#
#  S3 版（build_i2s_lib_espidf_esp32s3.sh）の対応物。**S3 版をそのまま流用しては
#  いけない**理由（2026-08-13・実測で確認した相違）:
#   1. **LX6 には GDMA が無い**（`SOC_GDMA_SUPPORTED` 非定義。I2S は自前の
#      内蔵 DMA を使う）。S3 版が入れている gdma.c / gdma_hal_ahb_v1.c /
#      gdma_hal_top.c / gdma_periph.c は LX6 では**不要かつ有害**
#      （S3 の libi2s.a を LX6 へリンクすると `undefined reference to 'GDMA'`
#      `undefined reference to 'SYSTEM'` で落ちる＝実測）。
#   2. **LX6 は TDM 非対応**（`SOC_I2S_SUPPORTS_TDM` 非定義）。i2s_tdm.c は入れない
#      （`esp_driver_i2s/CMakeLists.txt` の CONFIG_SOC_I2S_SUPPORTS_TDM 分岐に対応）。
#   3. **DAC 経路が要る**。M5Stack Core Basic のスピーカは
#      **NS4148 アンプ + GPIO25 の内蔵 DAC**（`M5Unified.cpp` の
#      `board_M5Stack` 枝: `use_dac=true` / `i2s_port=I2S_NUM_0` /
#      `pin_data_out=GPIO_NUM_25`）で、`Speaker_Class::_i2s_set_dac()` が
#      `rtc_gpio_init` / `rtc_gpio_set_direction` / `rtc_gpio_pullup_dis` /
#      `rtc_gpio_pulldown_dis` を呼ぶ。⇒ `esp_driver_gpio/src/rtc_io.c` と
#      その HAL/SoC 対を本 .a へ入れる（S3 版には無い群）。
#
#  これはコンパイル＋リンクまでである。**実機で音が出るかは別に測ること**
#  （本プロジェクトは「リンクが通る」を「動く」と読む誤りを既に踏んでいる）。
set -u
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
build_guard_init

ESPIDF="${ESPIDF:-$REPO/esp-idf}"
I2SDIR="$ESPIDF/components/esp_driver_i2s"
FMP3="$REPO/fmp3/fmp3_core"; FMP3_PORT="$REPO/fmp3"
OUT="$REPO/esp/lib/i2s_esp32_espidf"; OBJ="$OUT/obj"

export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc; AR=xtensa-esp32-elf-ar
require_toolchain "$CC" "$AR"
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32_devkitc_gcc \
-I$FMP3_PORT/arch/xtensa_gcc/esp32 -I$FMP3_PORT/arch/xtensa_gcc/common \
-I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32_espidf.txt")
#  i2s 固有の追加 include（S3 版コメント 1〜2 に対応。LX6 は GDMA を持たないが
#  `esp_hw_support/dma/include` は `esp_private/gdma.h` の推移 include を満たす
#  ためだけに残す——中身は `SOC_GDMA_SUPPORTED` で落ちる）。
I2S_INC="-I$REPO/m5/compat -I$REPO/esp/shim \
-I$I2SDIR/include -I$ESPIDF/components/esp_driver_gpio/include \
-I$ESPIDF/components/esp_ringbuf/include \
-I$ESPIDF/components/esp_hw_support/dma/include \
-I$ESPIDF/components/esp_hw_support/port/include \
-I$ESPIDF/components/esp_hw_support/ldo/include"
CAPS="-DMALLOC_CAP_8BIT=4 -DMALLOC_CAP_DMA=8 -DMALLOC_CAP_INTERNAL=2048 -DMALLOC_CAP_DEFAULT=4096"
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

echo "=== esp_driver_i2s (LX6, ESPIDF) ==="
#  LX6 で要るのはこの 4 本（i2s_tdm.c は SOC_I2S_SUPPORTS_TDM 非定義なので入れない）。
for f in i2s_common i2s_std i2s_pdm i2s_platform; do
	comp "$I2SDIR/$f.c" "i2s_$f"
done

echo "=== 依存（HAL / SoC / GPIO / RTCIO / clk_tree）==="
comp "$ESPIDF/components/hal/i2s_hal.c"                       "i2s_dep_hal"
comp "$ESPIDF/components/soc/esp32/i2s_periph.c"              "i2s_dep_periph"
comp "$ESPIDF/components/esp_hw_support/port/esp32/esp_clk_tree.c" "i2s_dep_clktree"
comp "$ESPIDF/components/esp_hw_support/esp_gpio_reserve.c"   "i2s_dep_gpiores"
comp "$ESPIDF/components/esp_driver_gpio/src/gpio.c"          "i2s_dep_gpio"
comp "$ESPIDF/components/hal/esp32/clk_tree_hal.c"            "i2s_dep_clktreehal"
comp "$ESPIDF/components/hal/hal_utils.c"                     "i2s_dep_halutils"
comp "$ESPIDF/components/esp_hw_support/port/esp_clk_tree_common.c" "i2s_dep_clktreecommon"
#  regi2c_ctrl_read_reg_mask（LX6 固有・リンク実測で判明）:
#    LX6 の `clk_tree_hal.c` は `clk_hal_apll_get_freq_hz()` で APLL の分周値を
#    **アナログ側レジスタ(I2C)** から読む。S3 の clk_tree_hal.c にはこの経路が無い。
#    実行時に APLL 経路へ入るわけではない（M5Unified は
#      `I2S_CLK_SRC_PLL_160M` を指定する）が、**リンクには実体が要る**。
comp "$ESPIDF/components/esp_hw_support/regi2c_ctrl.c"        "i2s_dep_regi2c"
#  periph_rtc_apll_acquire/release/freq_set（同上・LX6 固有）:
#    `i2s_std.c` / `i2s_pdm.c` は `SOC_I2S_SUPPORTS_APLL` のとき APLL の
#    確保/解放を呼ぶ。S3 は APLL 非対応なので S3 版には現れない依存。
comp "$ESPIDF/components/esp_hw_support/clk_ctrl_os.c"        "i2s_dep_clkctrlos"
#  APLL 三点セットの fail-closed スタブ（理由は当該ファイル冒頭。IDF の
#  rtc_clk.c を持ってくると libbt_hal.a と多重定義になるため入れない）。
comp "$REPO/esp/shim/esp_shim_apll_stub_lx6.c"                "i2s_dep_apllstub"
#  esp_clock_output_{start,stop}（LX6 固有・リンク実測）:
#    LX6 の I2S は MCLK をピンへ出すのに汎用のクロック出力機能を使う
#    （S3 は I2S 自身が MCLK ピンを持つのでこの依存が出ない）。
#    M5Unified は `pin_mck` を指定しないので実行時には通らないが、
#    リンクには実体が要る（**IDF のものを使う**。自前実装しない）。
comp "$ESPIDF/components/esp_hw_support/esp_clock_output.c"   "i2s_dep_clkout"
#  gpio_hal_iomux_out（LX6 の gpio.c が使う。S3 版では別経路で解決していた）
comp "$ESPIDF/components/hal/gpio_hal.c"                      "i2s_dep_gpiohal"
#  DAC 経路（LX6 固有・上のコメント 3）
comp "$ESPIDF/components/esp_driver_gpio/src/rtc_io.c"        "i2s_dep_rtcio"
comp "$ESPIDF/components/hal/rtc_io_hal.c"                    "i2s_dep_rtciohal"
comp "$ESPIDF/components/soc/esp32/rtc_io_periph.c"           "i2s_dep_rtcioperiph"

"$AR" rcs "$OUT/libi2s.a" "$OBJ"/i2s_*.o 2>/dev/null
echo "compiled=$n fail=$fail  libi2s.a: $(ls -la "$OUT/libi2s.a" 2>/dev/null | awk '{print $5}')"

#  要求集合が本当に入っているかを**ここで確かめる**。
#  S3 版の 8 個に、LX6 の DAC 経路が要求する rtc_gpio_* 4 個を足す
#  （**実測で足りないと言われたものだけ**を足している）。
miss=0
for s in i2s_new_channel i2s_del_channel i2s_channel_enable i2s_channel_disable \
         i2s_channel_read i2s_channel_write i2s_channel_init_std_mode \
         i2s_channel_init_pdm_rx_mode \
         rtc_gpio_init rtc_gpio_set_direction rtc_gpio_pullup_dis rtc_gpio_pulldown_dis; do
	if ! xtensa-esp32-elf-nm "$OUT/libi2s.a" 2>/dev/null | grep -qE " T $s\$"; then
		echo "  MISSING SYMBOL: $s" | tee -a "$OUT/build_err.log"
		miss=$((miss+1))
	fi
done
echo "要求 12 シンボルのうち欠落=$miss"

#  GDMA を引き込んでいないことの確認（LX6 には GDMA が無い。S3 の .a を
#    そのまま持ってきた場合はここで捕まる）。
if xtensa-esp32-elf-nm "$OUT/libi2s.a" 2>/dev/null | awk '$1=="U"{print $2}' | grep -qE '^(GDMA|gdma_)'; then
	echo "  GDMA への参照がある（LX6 には GDMA が無い）" | tee -a "$OUT/build_err.log"
	miss=$((miss+1))
fi

# ------------------------------------------------------------------------
#  キューの写像先の確認（S3 版と同じ。fail-closed）
# ------------------------------------------------------------------------
#
#  2026-08-15（BL-G-3 段2・リング一本化）: 要求する記号を `m5_que_recv` から
#  `esp_shim_ring_recv` へ更新した。写像先が `m5/compat/freertos/queue.h` で
#  `m5_que_*` -> `esp_shim_ring_*` へ移り、`m5_que_*` の実装そのものが
#  `m5/shim/m5_kernel_shim.c` から撤去されたため。**禁止側は 2 つになった**:
#    - `esp_shim_queue_*`  … DTQ 実体（ISR から受信できない＝H4 の再来）
#    - `m5_que_*`          … 撤去済み（古い .a の使い回しをここで捕まえる。
#                            リンク時にも未定義参照で落ちるが、原因が
#                            分かる場所で落とす方が速い）
_u="$(xtensa-esp32-elf-nm "$OUT/libi2s.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u)"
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

require_zero_fail "$_bad" "$OUT/build_err.log"
require_zero_fail "$fail" "$OUT/build_err.log"
require_zero_fail "$miss" "$OUT/build_err.log"
require_file "$OUT/libi2s.a" "libi2s.a 生成"
build_success "OK: libi2s.a (LX6) (compiled=$n fail=$fail missing=$miss)"
