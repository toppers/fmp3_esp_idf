#!/bin/bash
#  S3(LX7)版: ESP-IDF の PSRAM 一式（esp_psram + esp_mm + hal + mspi timing）を
#  esp-idf submodule 供給のヘッダでコンパイルし libpsram.a にする。
#
#  なぜこれが要るか（目標「S3Core の周辺回路を FMP3 ベースで使用可能とする」）:
#  CoreS3 は **8MB PSRAM・Quad** を積んでいる（M5Stack 公式仕様）。
#  内蔵 DRAM は 276,224 B しかなく、カメラ(168,960 B)と無線(≈200,000 B)は同居できない。
#  ⇒ **PSRAM が使えれば制約が消える。**
#
#  番地の取り合いに注意（`非公開作業記録/20260726-cores3-psram/INVESTIGATION.md`）:
#  PSRAM の仮想窓 0x3C000000-0x3E000000 の**中に**我々の DROM(0x3C100000) がある。
#  IDF は `_instruction_reserved_*` / `_rodata_reserved_*` を読んでそこを除外する。
#  ⇒ **リンカ側で 4 本を定義済み**（`esp32s3_xip*.ld`。app_xip.bin はバイト不変を実測）。
#
#  設定について（2026-07-26 に実測で分かったこと）:
#  vendored の `esp/config/esp32s3/sdkconfig.h:1015` には
#  `#define CONFIG_SPIRAM_MODE_OCT 1` があるが、**`#ifdef CONFIG_ESP32S3_SPIRAM_MODE_OCT`
#  の中**にあり、そのガードはどこでも成立しない（プリプロセッサで確認済み）。
#  ⇒ **「octal を主張している」のではなく「PSRAM の設定が一切無い」**が正しい。
#  ⇒ ここで **quad として明示的に与える**。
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
OUT="$REPO/esp/lib/psram_esp32s3_espidf"; OBJ="$OUT/obj"

export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32s3-elf-gcc; AR=xtensa-esp32s3-elf-ar
#  2026-08-04: mkdir/コンパイル/ar（$OBJ・$OUT を上書きしうる）より前にツールが
#  実際に起動できることを確かめる（build_check.sh の require_toolchain 冒頭コメント参照）。
require_toolchain "$CC" "$AR"
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32s3_devkitc_gcc \
-I$FMP3_PORT/arch/xtensa_gcc/esp32s3 -I$FMP3_PORT/arch/xtensa_gcc/common \
-I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32s3_espidf.txt")

#  実測で必要と判明した include（1 本ずつ足した。推測で足していない）
PS_INC="-I$REPO/m5/compat -I$REPO/esp/shim \
-I$ESPIDF/components/esp_psram/include \
-I$ESPIDF/components/esp_psram/device/include \
-I$ESPIDF/components/esp_psram/xip_impl/include \
-I$ESPIDF/components/esp_mm/include \
-I$ESPIDF/components/esp_hw_support/mspi_timing_tuning/include \
-I$ESPIDF/components/esp_hw_support/mspi_timing_tuning/port/esp32s3 \
-I$ESPIDF/components/esp_hw_support/mspi_timing_tuning/tuning_scheme_impl/include \
-I$ESPIDF/components/bootloader_support/include \
-I$ESPIDF/components/bootloader_support/bootloader_flash/include \
-I$ESPIDF/components/spi_flash/include \
-I$ESPIDF/components/esp_hw_support/dma/include \
-I$ESPIDF/components/esp_hw_support/port/include"

#  PSRAM の設定（Kconfig 由来。BLE/i2s と同じ流儀で -D で与える）
#  S3 の既定は **quad**（`esp_psram/esp32s3/Kconfig.spiram:13`）。
#  2026-07-26（実機 p71 のクラッシュを受けて）: **フラッシュ周波数を明示する。**
#  `mspi_timing_tuning_configs.h` は
#      #if CONFIG_ESPTOOLPY_FLASHFREQ_20M … 40M … 80M
#      #else  MSPI_TIMING_FLASH_MODULE_CLOCK 120     ← **未定義だとここへ落ちる**
#  となっており、120MHz と見なされて `MSPI_TIMING_FLASH_NEEDS_TUNING` が真になる。
#  ⇒ `mspi_timing_enter_low_speed_mode()` が **フラッシュのクロックを変更**し、
#  **フラッシュから命令フェッチしている最中**（XIP）なので即クラッシュした
#  （実機 p71: LoadProhibited @ mspi_timing_config_set_flash_clock）。
#  ⇒ **80M/STR を明示すれば `80 > 80` は偽で、チューニングは走らない。**
#  これは「未定義が最も攻撃的な既定に落ちる」型の罠である。
PSCFG="-DCONFIG_SPIRAM=1 -DCONFIG_SPIRAM_MODE_QUAD=1 -DCONFIG_SPIRAM_TYPE_AUTO=1 \
-DCONFIG_ESPTOOLPY_FLASHFREQ_80M=1 -DCONFIG_ESPTOOLPY_FLASH_SAMPLE_MODE_STR=1 \
-DCONFIG_SPIRAM_SPEED=40 -DCONFIG_SPIRAM_SPEED_40M=1 \
-DCONFIG_SPIRAM_CLK_IO=30 -DCONFIG_SPIRAM_CS_IO=26 \
-DCONFIG_SPIRAM_USE_CAPS_ALLOC=1"
CAPS="-DMALLOC_CAP_8BIT=4 -DMALLOC_CAP_DMA=8 -DMALLOC_CAP_INTERNAL=2048 \
-DMALLOC_CAP_DEFAULT=4096 -DMALLOC_CAP_SPIRAM=1024 -DMALLOC_CAP_32BIT=2"
FORCE="-include esp_heap_caps.h"

CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP \
$FMP3_INC $PS_INC $INC $PSCFG $CAPS $FORCE -DTOPPERS_ESPIDF_SUPPLY ${EXTRA_OFLAGS:-}"

mkdir -p "$OBJ"; : > "$OUT/build_err.log"
n=0; fail=0
comp() {
	if $CC $CFLAGS "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log"; then n=$((n+1));
	else fail=$((fail+1)); echo "  FAIL: $1" | tee -a "$OUT/build_err.log"; fi
}

echo "=== esp_psram / esp_mm / hal (S3, quad) ==="
comp "$ESPIDF/components/esp_psram/system_layer/esp_psram.c"          "ps_psram"
comp "$ESPIDF/components/esp_psram/system_layer/esp_psram_mspi.c"     "ps_mspi"
comp "$ESPIDF/components/esp_psram/device/esp_psram_impl_ap_quad.c"   "ps_impl_quad"
comp "$ESPIDF/components/esp_mm/esp_mmu_map.c"                        "ps_mmu_map"
comp "$ESPIDF/components/hal/mmu_hal.c"                               "ps_mmu_hal"
comp "$ESPIDF/components/hal/cache_hal.c"                             "ps_cache_hal"

#  2 巡目の実測で判明した群（未定義 54 の内訳から。推測で足していない）
echo "=== 依存（ext_mem_layout / cache_utils / mspi timing）==="
#  g_mmu_mem_regions（esp_mmu_map が読む「この chip の外部メモリ地図」）
comp "$ESPIDF/components/esp_mm/port/esp32s3/ext_mem_layout.c"        "ps_extmem_layout"
#  esp_cache_{freeze,sync_ops}_*（キャッシュ操作中の割込み・排他）
comp "$ESPIDF/components/esp_mm/esp_cache_utils.c"                    "ps_cache_utils"
#  esp_gpio_reserve（i2s 用にも同じものを作っている。単独リンクのため本 .a にも入れる）
comp "$ESPIDF/components/esp_hw_support/esp_gpio_reserve.c"           "ps_gpio_reserve"
#  mspi_timing_{psram_tuning,enter_high_speed_mode,enter_low_speed_mode}
comp "$ESPIDF/components/esp_hw_support/mspi_timing_tuning/mspi_timing_tuning.c"                     "ps_mspi_tuning"
comp "$ESPIDF/components/esp_hw_support/mspi_timing_tuning/port/esp32s3/mspi_timing_config.c"        "ps_mspi_cfg"
comp "$ESPIDF/components/esp_hw_support/mspi_timing_tuning/port/esp32s3/mspi_timing_by_mspi_delay.c" "ps_mspi_delay"

#  ============================================================================
#  ROM キャッシュ書戻しのパッチ（2026-07-28・段階2b-2 で必要になった）
#  ============================================================================
#  【なぜ要るか — 実測】`cache_hal_writeback_addr()` を実際に呼ぶと
#      undefined reference to `Cache_WriteBack_Addr'
#  でリンクが落ちる。ROM が提供するのは **`rom_Cache_WriteBack_Addr`**（接頭辞つき）で
#  あって、素の `Cache_WriteBack_Addr` **ではない**（`esp32s3.rom.ld:359-361` を実測）。
#  S3 の ROM 実装には既知バグ（`ESP_ROM_HAS_CACHE_WRITEBACK_BUG`）があり、
#    IDF は **C ラッパ＋アセンブリ補助**でパッチしている。
#  **「整列を保証すれば ROM 版を直接呼べるはず」で済ませない**——
#    それは文書化された HW バグに対する**推測**である。IDF と同じものをリンクする。
#  `cache_hal_invalidate_addr` の方は素の `Cache_Invalidate_Addr` が ROM に在るので
#    パッチ不要（同 ld:359）。
echo "=== ROM cache patch（Cache_WriteBack_Addr の S3 バグ回避）==="
#  `esp_rom_caps.h` は components/esp_rom/esp32s3/ 直下に在り、
#    build_incflags には入っていない（実測）。ここだけ追加する。
ROMPATCH_INC="-I$ESPIDF/components/esp_rom/esp32s3"
if $CC $CFLAGS $ROMPATCH_INC \
      "$ESPIDF/components/esp_rom/patches/esp_rom_cache_esp32s2_esp32s3.c" \
      -o "$OBJ/ps_rom_cache.o" 2>>"$OUT/build_err.log"; then n=$((n+1));
else fail=$((fail+1)); echo "  FAIL: esp_rom_cache_esp32s2_esp32s3.c" | tee -a "$OUT/build_err.log"; fi
#  アセンブリ補助（cache_writeback_items_freeze）。.S なので comp() ではなく直接叩く。
if $CC -c -mlongcalls -x assembler-with-cpp $FMP3_INC $PS_INC $INC $PSCFG \
      "$ESPIDF/components/esp_rom/patches/esp_rom_cache_writeback_esp32s3.S" \
      -o "$OBJ/ps_rom_cache_wb.o" 2>>"$OUT/build_err.log"; then n=$((n+1));
else fail=$((fail+1)); echo "  FAIL: esp_rom_cache_writeback_esp32s3.S" | tee -a "$OUT/build_err.log"; fi

"$AR" rcs "$OUT/libpsram.a" "$OBJ"/ps_*.o 2>/dev/null
echo "compiled=$n fail=$fail  libpsram.a: $(ls -la "$OUT/libpsram.a" 2>/dev/null | awk '{print $5}')"

#  要求集合が本当に入っているかをここで確かめる（「.a ができた」は中身の保証ではない）
miss=0
for s in esp_psram_init esp_psram_get_size esp_mmu_map_init mmu_hal_map_region \
		 cache_hal_writeback_addr cache_hal_invalidate_addr Cache_WriteBack_Addr; do
	if ! xtensa-esp32s3-elf-nm "$OUT/libpsram.a" 2>/dev/null | grep -qE " T $s\$"; then
		echo "  MISSING SYMBOL: $s" | tee -a "$OUT/build_err.log"; miss=$((miss+1))
	fi
done
echo "要求シンボルの欠落=$miss"
echo "未定義参照（シムが供給すべき集合の目安）=$(xtensa-esp32s3-elf-nm "$OUT/libpsram.a" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u | wc -l)"

require_zero_fail "$fail" "$OUT/build_err.log"
require_zero_fail "$miss" "$OUT/build_err.log"
require_file "$OUT/libpsram.a" "libpsram.a 生成"
build_success "OK: libpsram.a (compiled=$n fail=$fail missing=$miss)"
