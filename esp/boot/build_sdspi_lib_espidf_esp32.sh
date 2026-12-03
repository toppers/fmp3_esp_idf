#!/bin/bash
#  LX6(classic ESP32)版: ESP-IDF の SPI master ＋ SD(SPI モード) 一式を libsdspi.a にする。
#
#  なぜこれが要るか（`非公開作業記録/20260726-cores3-microsd/`）:
#  M5GFX の `lgfx::v1::spi::readBytes` は **64 バイトで黙って切り詰め**
#  （`common.cpp:914` の `if (len > 64) len = 64;`・戻り値なし＝**fail-open**）、
#  さらに **連続呼び出しの境界でデータが化ける**（刻みを変えると化ける位置も動くことを実測）。
#  ⇒ **表示のための API をバルク転送に使うのは無理**。IDF の SPI を持ってくる。
#  前例 6 本: build_{wpa_libs,mbedtls_tls,lwip_lib,bt_hal_lib,i2s_lib,psram_lib}_espidf_*.sh
#
#  上位まで IDF にある（自前で SD プロトコルを書かない）:
#    esp_driver_spi(spi_master) → esp_driver_sdspi(sdspi_host) → sdmmc(cmd/init/sd/io/mmc)
#  私が手書きした CMD0/CMD8/ACMD41/CMD17 は捨てる——
#    あの手書きは「読み出し位置の誤り」を 5 回踏んだ（p56〜p70）。
set -u
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
build_guard_init

ESPIDF="${ESPIDF:-$REPO/esp-idf}"
FMP3="$REPO/fmp3/fmp3_core"; FMP3_PORT="$REPO/fmp3"
OUT="$REPO/esp/lib/sdspi_esp32_espidf"; OBJ="$OUT/obj"

export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc; AR=xtensa-esp32-elf-ar
#  2026-08-04: 破壊操作（後段の rm -f "$OUT/libsdspi.a"）より前にツールが実際に
#  起動できることを確かめる（build_check.sh の require_toolchain 冒頭コメント参照）。
require_toolchain "$CC" "$AR"
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32_devkitc_gcc \
-I$FMP3_PORT/arch/xtensa_gcc/esp32 -I$FMP3_PORT/arch/xtensa_gcc/common \
-I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32_espidf.txt")

#  実測で必要と判明した include（1 本ずつ足した。推測で足していない）
SD_INC="-I$REPO/m5/compat -I$REPO/esp/shim \
-I$ESPIDF/components/esp_driver_spi/include \
-I$ESPIDF/components/esp_driver_spi/include/esp_private \
-I$ESPIDF/components/esp_driver_gpio/include \
-I$ESPIDF/components/esp_driver_sdspi/include \
-I$ESPIDF/components/sdmmc/include \
-I$ESPIDF/components/esp_hw_support/dma/include \
-I$ESPIDF/components/esp_hw_support/port/include \
-I$ESPIDF/components/esp_ringbuf/include \
-I$ESPIDF/components/spi_flash/include \
-I$ESPIDF/components/esp_rom/include \
-I$ESPIDF/components/esp_rom/esp32 \
-I$ESPIDF/components/esp_mm/include"
CAPS="-DMALLOC_CAP_8BIT=4 -DMALLOC_CAP_DMA=8 -DMALLOC_CAP_INTERNAL=2048 \
-DMALLOC_CAP_DEFAULT=4096 -DMALLOC_CAP_32BIT=2"
#  `_lock_t` は newlib の <sys/lock.h>。spi_common.c は自分では include していない。
#  `-include esp_heap_caps.h` を**全体へ**足すのは駄目（実測）:
#  それを入れると newlib の `<strings.h>` の `__pure` が未定義になり、
#  **そこから先が全部崩れる**（spi_bus_lock.c が「storage class specified for
#  parameter」で壊れたのはこれが原因だった）。**必要なファイルだけに足す。**
FORCE="-include sys/lock.h"

#  ------------------------------------------------------------------------
#  診断用: IDF の SD ドライバに**もっと喋らせる**（既定 OFF・2026-07-26）
#  ------------------------------------------------------------------------
#  実機 p84 で `sdmmc_card_init` が失敗し、IDF 自身が失敗手順を名指しした:
#      E (0) sdmmc_sd: sdmmc_init_sd_if_cond: send_if_cond (1) returned 0x108
#  `0x108 = ESP_ERR_INVALID_RESPONSE`＝**CMD8 の応答が想定外**。
#  CMD0 はその前に通っている（`sdmmc_init.c:78` が CMD8=`:81` より前・
#    `sdspi_host.c:515-518` は CMD0 の前に 80 クロック出す）。
#
#  ⇒ **応答バイトそのものを見たい。** `ESP_LOGD` は
#  `LOG_LOCAL_LEVEL`（**TU 単位のコンパイル時ゲート**）で殺されているだけなので、
#  そこを上げれば喋る。IDF のソースは**書き換えない**。
#
#  既定は OFF——診断ログを常時吐くライブラリを既定にしない
#  （ログ量が観測対象を動かす。本セッションで実際に踏んだ型）。
#  使い方: `SDSPI_LOG_DEBUG=1 bash esp/boot/build_sdspi_lib_espidf_esp32.sh`
#  4=DEBUG。5=VERBOSE は hex ダンプが出て量が跳ねるので**既定では選ばない**。
SDSPI_LOG="${SDSPI_LOG_DEBUG:+-DLOG_LOCAL_LEVEL=4}"
if [ -n "$SDSPI_LOG" ]; then
	echo "  SDSPI_LOG_DEBUG=1: ESP_LOGD を有効化してビルドする（$SDSPI_LOG）"
fi

CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP \
$FMP3_INC $SD_INC $INC $CAPS $FORCE -DTOPPERS_ESPIDF_SUPPLY $SDSPI_LOG ${EXTRA_OFLAGS:-}"

mkdir -p "$OBJ"; : > "$OUT/build_err.log"
n=0; fail=0
#  $3 は**そのファイルだけ**の追加フラグ。
#  `-include` を全体へ足すと**他のファイルの解析順を壊す**（実測: stdio.h を全体へ
#    足したら spi_bus_lock.c が「storage class specified for parameter」で崩れた）。
#  ⇒ **必要なファイルだけに効かせる。**
comp() {
	if $CC $CFLAGS ${3:-} "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log"; then n=$((n+1));
	else fail=$((fail+1)); echo "  FAIL: $1" | tee -a "$OUT/build_err.log"; fi
}

echo "=== esp_driver_spi (SPI master) ==="
#  `spi_dma.c` を足す（2026-08-02・Task 3c で実測して判明。旧コメント破棄）:
#  旧コメントは「入れない・エラーが指したら足す」だったが、当時は
#  m5_spi_bus_stub_esp32.c の LCD 用スタブが spi_bus_initialize 等を無条件定義しており、
#  --gc-sections が spi_common.o/spi_master.o 自体を丸ごと捨てていたため
#  spi_dma_reset/spi_dma_start への未定義参照が**一度も表面化しなかった**
#  （Task 3c本体＝スタブのシンボル衝突を解消した結果、この未定義参照が実際に出た）。
#  `esp_private/spi_dma.h` の型は `#if !SOC_GDMA_SUPPORTED` の中にあり、
#  classic ESP32(LX6) は GDMA を持たない（SOC_GDMA_SUPPORTED=0）のでこの条件が真になり、
#  spi_common.c/spi_master.c が実際に spi_dma_reset/spi_dma_start を呼ぶ。
for f in spi_common spi_master spi_dma; do
	comp "$ESPIDF/components/esp_driver_spi/src/gpspi/$f.c" "sd_$f"
done
#  `spi_bus_lock.c` は `esp_hw_support/` に在る（esp_driver_spi ではない。実測）
#  `spi_share_hw_ctrl.h` は `esp_err_t` を使うのに `esp_err.h` を include していない（実測）
#  `<strings.h>` が使う `__pure` / `__pure2` は、このトゥールチェーンの
#  `sys/cdefs.h` に**定義が無い**（実測: grep で 0 件）。属性は助言なので**空にする**。
comp "$ESPIDF/components/esp_hw_support/spi_bus_lock.c" "sd_spi_bus_lock" \
     "-include esp_err.h -D__pure= -D__pure2="
echo "=== hal (SPI) ==="
comp "$ESPIDF/components/hal/spi_hal.c"             "sd_spi_hal"
comp "$ESPIDF/components/hal/spi_hal_iram.c"        "sd_spi_hal_iram"
comp "$ESPIDF/components/soc/esp32/spi_periph.c"   "sd_spi_periph"
#  3 巡目のリンク実測で判明した群（リンカが名を挙げたものだけ足している）
comp "$ESPIDF/components/hal/gpio_hal.c"            "sd_gpio_hal"
#  `rtc_io.c` は**入れない**（実測）: これを入れると `rtc_io_desc` `rtc_io_num_map`
#  `io_mux_force_disable_lp_io_clock` …と**RTC IO のサブシステム一式**を引き込む。
#  SD が要るのは `rtc_gpio_deinit` / `rtc_gpio_is_valid_gpio` の **2 本だけ**なので
#  **シムで 2 本だけ供給する**（m5/shim/m5_kernel_shim.c）。
#  「2 関数のためにサブシステムを丸ごと引き込まない」——依存を増やさない方を採る。
comp "$ESPIDF/components/sdmmc/sd_pwr_ctrl/sd_pwr_ctrl.c" "sd_pwr_ctrl"
#  4 巡目のリンク実測（案 A＝スタブを外した状態）で判明した群
#  `spi_share_hw_ctrl.h` は `esp_err_t` を使うのに include していない（spi_bus_lock.c と同じ）
comp "$ESPIDF/components/esp_hw_support/spi_share_hw_ctrl.c" "sd_spi_share_hw_ctrl" \
     "-include esp_err.h -D__pure= -D__pure2="
#  `esp_cache_get_alignment` は `esp_mm/heap_align_hw.c` に在る（実測。esp_cache.c は無い）
comp "$ESPIDF/components/esp_mm/heap_align_hw.c"            "sd_heap_align_hw"
#  `esp_cache_get_alignment` の**定義**は `esp_cache_msync.c`（実測。heap_align_hw.c は参照側）
comp "$ESPIDF/components/esp_mm/esp_cache_msync.c"          "sd_esp_cache_msync"
#  `cache_hal_get_cache_line_size`。libpsram.a にも同じものが在るが、
#  **SD 単独（PSRAM OFF）でも成立させる**ため本 .a にも入れる（重複は --start-group で解ける）。
#  `cache_hal.c`（汎用版）は**入れない**——esp32(classic)向けに未定義の
#  `CACHE_LL_DEFAULT_DBUS_MASK`/`CACHE_LL_DEFAULT_IBUS_MASK`を参照してコンパイル
#  エラーになる（実測）。IDF自身の`components/hal/CMakeLists.txt`が
#  `if(${target} STREQUAL "esp32") list(APPEND srcs "esp32/cache_hal_esp32.c")`と
#  明記しており、esp32(classic)はこちらが正しいソース（推測ではなくビルド設定に
#  書いてある通り）。
comp "$ESPIDF/components/hal/esp32/cache_hal_esp32.c"       "sd_cache_hal"
#  5 巡目のリンク実測（2026-08-02・Task 3c＝m5_spi_bus_stub_esp32.cのシンボル衝突を
#  解消した結果、初めてspi_common.o/spi_master.oが実際にリンクへ入り判明した群）。
#  上の spi_dma.c 追加コメントと同じ理由——LCD用スタブが自身の6+2関数を無条件定義していた
#  間は spi_common.o/spi_master.o が --gc-sections で丸ごと捨てられており、これらの
#  未定義参照は一度も表面化していなかった。
#  `gpio_func_sel`/`gpio_input_enable`/`gpio_iomux_input`/`gpio_iomux_output`は
#  `esp_driver_gpio/src/gpio.c`（`hal/gpio_hal.c`より上位のドライバ層。既存の
#  sd_gpio_hal は下位のHAL層で、上位のgpio.cは別に要る）。
comp "$ESPIDF/components/esp_driver_gpio/src/gpio.c"        "sd_gpio"
#  `esp_clk_tree_enable_src`/`esp_clk_tree_src_get_freq_hz`はチップ別実装
#  （`esp_hw_support/port/esp32/esp_clk_tree.c`。IDF自身の各chip portディレクトリに
#  同名ファイルがあり、esp32(classic)はこれが正しいソース——推測ではなくportディレクトリの
#  構成どおり。cache_hal_esp32.c と同じ「chip port を選ぶ」パターン）。
comp "$ESPIDF/components/esp_hw_support/port/esp32/esp_clk_tree.c" "sd_esp_clk_tree"
#  `esp_clk_tree.c`（上）が直接呼ぶ `clk_hal_apb_get_freq_hz`/`clk_hal_cpu_get_freq_hz`/
#  `clk_hal_xtal_get_freq_mhz`/`clk_hal_apll_get_freq_hz` の実体（`hal/esp32/clk_tree_hal.c`）。
#  同ファイルには `clk_hal_lp_slow_get_freq_hz` も同居するが、これは
#  `esp_clk_tree_lp_slow_get_freq_hz`（`esp_clk_tree_common.c`側）からしか呼ばれない。
#  下記のとおり `esp_clk_tree_common.c` は**あえてリンクしない**
#  （m5_kernel_shim.c 側にシムを置いた・理由は当該コメント参照）ので、
#  `--gc-sections`（-ffunction-sections と対）が `clk_hal_lp_slow_get_freq_hz` の
#  section を「どこからも参照されない」として自動的に落とし、その先の
#  `regi2c_ctrl_read_reg_mask` 等の巨大な依存（rtc_clk.c→esp_sleep一式）を
#  要求しない（実測で確認：Task 3c）。
comp "$ESPIDF/components/hal/esp32/clk_tree_hal.c"          "sd_clk_tree_hal"
#  `clk_hal_apll_get_freq_hz`（`esp_clk_tree.c`のSOC_MOD_CLK_APLL枝が直接呼ぶ・
#  gc-sectionsで落とせない）が`regi2c_ctrl_read_reg_mask`を要求する。
#  `regi2c_ctrl.c`単体は rtc_clk.c/rtc_time.c/esp_clk.c への依存を持たない
#  （実測・regi2c_ctrl.c内で完結。esp_rom_regi2c_*はROM関数・esp_shim_m5_enter/exit_criticalは
#  既存m5_kernel_shim.c/esp_shimが供給、esp_log_timestamp/esp_rom_printfは他のIDFファイルと
#  共有で既に解決済み）。
comp "$ESPIDF/components/esp_hw_support/regi2c_ctrl.c"      "sd_regi2c_ctrl"
#  `esp_clk_tree_common.c` は**入れない**（意図的）: `esp_clk_tree_{lp_slow,lp_fast,
#  rc_fast,rc_fast_d256,xtal32k}_get_freq_hz` の本物の実装は regi2c_ctrl.c→
#  rtc_time.c→esp_clk.c→rtc_clk.c→esp_sleep一式まで芋づる式に依存が伸びる
#  （実測。rtc_io.c を避けた既存方針＝`m5_kernel_shim.c` の rtc_gpio_is_valid_gpio
#  コメントと同じ理由）。classic ESP32 の SPI2/SPI3 はクロック源選択を持たず、
#  spi_master.c は常に SOC_MOD_CLK_APB だけを問い合わせる（clk_hal_apb_get_freq_hz、
#  上で足した clk_tree_hal.c が提供）ので、この5関数は**呼ばれない**。
#  リンカ解決のためだけに `m5_kernel_shim.c`（`#if defined(TOPPERS_ESP32_LX6)` 内）
#  へ直接シムした（詳細・安全性の根拠は当該コメント参照）。
echo "=== esp_driver_sdspi (SD over SPI) ==="
for f in sdspi_host sdspi_transaction sdspi_crc; do
	comp "$ESPIDF/components/esp_driver_sdspi/src/$f.c" "sd_$f"
done
echo "=== sdmmc (カード初期化・コマンド) ==="
for f in sdmmc_cmd sdmmc_common sdmmc_init sdmmc_sd sdmmc_mmc; do
	comp "$ESPIDF/components/sdmmc/$f.c" "sd_$f"
done
#  `sdmmc_io.c` だけ `stdout` を使うのに `<stdio.h>` を include していない（実測）。
#  `stdout` を使うのは `sdmmc_io_print_cis_info()`（**CIS のデバッグ表示だけ**）で、
#  カード初期化経路からは呼ばれない。本ポートの `<stdio.h>` は `stdout` を持たないので
#  **0 を与えて通す**。呼ばれたら NULL を渡すことになるが、**呼ばれない**
#  （呼ぶのは `sdmmc_io_print_cis_info` だけ＝アプリが明示的に呼ぶ関数）。
#  `sdmmc_io.c` 自体は必要——`sdmmc_init.c` が `sdmmc_init_io*` / `sdmmc_io_reset` を呼ぶ。
comp "$ESPIDF/components/sdmmc/sdmmc_io.c" "sd_sdmmc_io" "-D__pure= -D__pure2= -Dstdout=0"

#  ------------------------------------------------------------------------
#  書庫は**毎回作り直す**（2026-07-26 に実害を見つけて直した）
#  ------------------------------------------------------------------------
#  【何が起きていたか】`ar rcs` は**追加／置換**であって作り直しではない。
#  ⇒ **ソース一覧から外したファイルの .o が書庫に残り続ける。**
#  実測: `ar t libsdspi.a` に **`sd_rtc_io.o` が居た**——`rtc_io.c` は
#  「2 関数のために RTC IO 一式を引き込む」ので**一覧から外し、シムのスタブ 2 本に
#  置き換えた**はずのものである（`$OBJ` には既に無い）。
#
#  今回は**無害だった**（`rtc_gpio_*` はシム側の常時リンクされる .o が先に供給するので
#  書庫メンバは引かれない）。しかし「書庫の中身が現在のソース一覧の関数でない」のは
#  **いつ足を掬われても文句を言えない状態**である。
#  これは本セッションで狩ってきた「生成物が入力の関数になっていない」型そのもの。
#
#  ⇒ **古い .a と古い .o を消してから作る。** これで
#    「書庫の中身＝今のソース一覧」が**構造的に保証**される。
rm -f "$OUT/libsdspi.a"
"$AR" rcs "$OUT/libsdspi.a" "$OBJ"/sd_*.o 2>/dev/null
#  作り直したことの確認: メンバ数と .o の数が一致すること（fail-closed）。
_nmem="$("$AR" t "$OUT/libsdspi.a" 2>/dev/null | wc -l)"
_nobj="$(ls "$OBJ"/sd_*.o 2>/dev/null | wc -l)"
if [ "$_nmem" != "$_nobj" ]; then
	echo "  書庫のメンバ数($_nmem) と .o の数($_nobj) が違う＝古いメンバが残っている"
	echo "  \$OBJ に無いメンバ:"
	"$AR" t "$OUT/libsdspi.a" | sort > /tmp/.sdspi_mem.$$
	ls "$OBJ"/sd_*.o | xargs -n1 basename | sort > /tmp/.sdspi_obj.$$
	comm -23 /tmp/.sdspi_mem.$$ /tmp/.sdspi_obj.$$ | sed 's/^/    /'
	rm -f /tmp/.sdspi_mem.$$ /tmp/.sdspi_obj.$$
	fail=$((fail+1))
else
	echo "  書庫のメンバ数=$_nmem（.o と一致＝古いメンバ無し）"
fi
echo "compiled=$n fail=$fail  libsdspi.a: $(ls -la "$OUT/libsdspi.a" 2>/dev/null | awk '{print $5}')"

#  要求集合が本当に入っているかをここで確かめる（「.a ができた」は中身の保証ではない）
miss=0
for s in spi_bus_initialize spi_bus_add_device sdspi_host_init sdspi_host_init_device \
         sdmmc_card_init sdmmc_read_sectors; do
	if ! xtensa-esp32-elf-nm "$OUT/libsdspi.a" 2>/dev/null | grep -qE " T $s\$"; then
		echo "  MISSING SYMBOL: $s" | tee -a "$OUT/build_err.log"; miss=$((miss+1))
	fi
done
echo "要求 6 シンボルのうち欠落=$miss"
echo "未定義参照（シムが供給すべき集合の目安）=$(xtensa-esp32-elf-nm "$OUT/libsdspi.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u | wc -l)"

#  ------------------------------------------------------------------------
#  写像先の一致確認（2026-08-03・H4 の再発防止・fail-closed）
#  ------------------------------------------------------------------------
#  本 .a は `m5/compat/freertos/queue.h` を通してキューを使う。写像先が
#  **ISR 安全なリングバッファ（`m5_que_*`）**になっていること、DTQ 側
#  （`esp_shim_queue_*`＝`trcv_dtq`/`prcv_dtq` はタスク文脈専用で ISR から使えない）を
#  参照していないことを、**生成物の未定義シンボルで**確かめる。
#  2026-08-03 第2段で queue.h の分岐そのものを無くしたので、通常この検査は必ず通る。
#    それでも残すのは、**将来また分岐が入ったときに黙って壊れないため**である
#    （H4 はまさに「.a だけが別の写像先を見ていた」形で復活しかけた）。
#
#  2026-08-15（BL-G-3 段2・リング一本化）: 要求する記号を `m5_que_recv` から
#  `esp_shim_ring_recv` へ更新した。写像先が `m5/compat/freertos/queue.h` で
#  `m5_que_*` -> `esp_shim_ring_*` へ移り、`m5_que_*` の実装そのものが
#  `m5/shim/m5_kernel_shim.c` から撤去されたため。**禁止側は 2 つになった**:
#    - `esp_shim_queue_*`  … DTQ 実体（ISR から受信できない＝H4 の再来）
#    - `m5_que_*`          … 撤去済み（古い .a の使い回しをここで捕まえる。
#                            リンク時にも未定義参照で落ちるが、原因が
#                            分かる場所で落とす方が速い）
_u="$(xtensa-esp32-elf-nm "$OUT/libsdspi.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u)"
_bad=0
if ! echo "$_u" | grep -q '^esp_shim_ring_recv$'; then
	#  2026-08-03（T-5・A-6）案内の訂正: 旧文言は「-DM5_SDSPI が効いていない」と
	#  書いていたが、**その `-D` はもう存在しない**（本台本は M5_SDSPI を渡さない）。
	#  写像先は同日の第2段で `m5/compat/freertos/queue.h` が**無条件に** `m5_que_*` へ
	#  固定したので、ここが落ちる原因は「-D の渡し忘れ」ではない。
	echo "  写像先が違う: esp_shim_ring_recv への未定義参照が無い"
	echo "     ⇒ 疑うのは (a) m5/compat/freertos/queue.h の写像先が変わった"
	echo "                (b) \$OBJ に古い .o が残っている（本台本は毎回 rm するので通常起きない）"
	echo "                (c) include パスが m5/compat/freertos を拾っていない"
	_bad=1
fi
if echo "$_u" | grep -q '^esp_shim_queue_'; then
	echo "  写像先が違う: esp_shim_queue_* を参照している（DTQ 実体＝ISR から受信できない）"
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
require_file "$OUT/libsdspi.a" "libsdspi.a 生成"
build_success "OK: libsdspi.a (compiled=$n fail=$fail missing=$miss)"
