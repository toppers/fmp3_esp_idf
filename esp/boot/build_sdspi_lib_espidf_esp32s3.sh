#!/bin/bash
#  S3(LX7)版: ESP-IDF の SPI master ＋ SD(SPI モード) 一式を libsdspi.a にする。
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
OUT="$REPO/esp/lib/sdspi_esp32s3_espidf"; OBJ="$OUT/obj"

export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32s3-elf-gcc; AR=xtensa-esp32s3-elf-ar
#  2026-08-04: 破壊操作（後段の rm -f "$OUT/libsdspi.a"）より前にツールが実際に
#  起動できることを確かめる（build_check.sh の require_toolchain 冒頭コメント参照）。
require_toolchain "$CC" "$AR"
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32s3_devkitc_gcc \
-I$FMP3_PORT/arch/xtensa_gcc/esp32s3 -I$FMP3_PORT/arch/xtensa_gcc/common \
-I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32s3_espidf.txt")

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
-I$ESPIDF/components/esp_rom/esp32s3 \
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
#  使い方: `SDSPI_LOG_DEBUG=1 bash esp/boot/build_sdspi_lib_espidf_esp32s3.sh`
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
#  `spi_dma.c` は**入れない**——`esp_private/spi_dma.h` の型は `#if !SOC_GDMA_SUPPORTED`
#  の中にあり、**S3 は GDMA を持つので対象外**である（実測: 型が未定義でコンパイル不能）。
#  ディレクトリを見て推測で足したのが誤りだった。**エラーが指したものだけ足す**。
for f in spi_common spi_master; do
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
comp "$ESPIDF/components/soc/esp32s3/spi_periph.c"  "sd_spi_periph"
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
comp "$ESPIDF/components/hal/cache_hal.c"                   "sd_cache_hal"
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
	if ! xtensa-esp32s3-elf-nm "$OUT/libsdspi.a" 2>/dev/null | grep -qE " T $s\$"; then
		echo "  MISSING SYMBOL: $s" | tee -a "$OUT/build_err.log"; miss=$((miss+1))
	fi
done
echo "要求 6 シンボルのうち欠落=$miss"
echo "未定義参照（シムが供給すべき集合の目安）=$(xtensa-esp32s3-elf-nm "$OUT/libsdspi.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u | wc -l)"

# ------------------------------------------------------------------------
#  キューの写像先の確認（2026-08-03・H4 の再発防止・fail-closed）
# ------------------------------------------------------------------------
#  本 .a は `m5/compat/freertos/queue.h` を通してキューを使う。ESP-IDF の SPI ISR は
#  次の転送を `xQueueReceiveFromISR` で取り出すが、`esp/shim/esp_shim.c` の DTQ 実装は
#  `trcv_dtq`/`prcv_dtq`＝**タスク文脈専用**なので ISR からは必ず失敗し、「空」と
#  区別が付かない 0 を返す（LX6 で実際に踏んだ＝H4。`非公開作業記録/20260803-lx6-sd-h4/`）。
#  **古い .a を使い回すと、リンクは通るのに H4 が黙って復活する**——実際、本 .a の
#    2026-07-27 版は `esp_shim_queue_*` を参照したままだった。生成物で確かめる。
#
#  2026-08-15（BL-G-3 段2・リング一本化）: 要求する記号を `m5_que_recv` から
#  `esp_shim_ring_recv` へ更新した。写像先が `m5/compat/freertos/queue.h` で
#  `m5_que_*` -> `esp_shim_ring_*` へ移り、`m5_que_*` の実装そのものが
#  `m5/shim/m5_kernel_shim.c` から撤去されたため。**禁止側は 2 つになった**:
#    - `esp_shim_queue_*`  … DTQ 実体（ISR から受信できない＝H4 の再来）
#    - `m5_que_*`          … 撤去済み（古い .a の使い回しをここで捕まえる。
#                            リンク時にも未定義参照で落ちるが、原因が
#                            分かる場所で落とす方が速い）
_u="$(xtensa-esp32s3-elf-nm "$OUT/libsdspi.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u)"
_bad=0
if ! echo "$_u" | grep -q '^esp_shim_ring_recv$'; then
	echo "  写像先が違う: esp_shim_ring_recv への未定義参照が無い"; _bad=1
fi
if echo "$_u" | grep -q '^esp_shim_queue_'; then
	echo "  写像先が違う: esp_shim_queue_* を参照している（ISR から受信できない）"
	echo "$_u" | grep '^esp_shim_queue_' | sed 's/^/    /'; _bad=1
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
