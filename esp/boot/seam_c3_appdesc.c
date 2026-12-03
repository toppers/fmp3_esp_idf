/*
 *  seam-C3（ESP32-C3 / RV32）: esp_app_desc スタブ。
 *
 *  型: esp/boot/seam_c6_appdesc.c。構造体レイアウトはチップ非依存だが、
 *  version/project_name は C3 を名乗る（採取ログの読み手を誤らせないため）。
 *
 *  【なぜ要るか（一次資料）】
 *  esp-idf v5.5.4 の esp_image_format.c は `#if !CONFIG_IDF_TARGET_ESP32` の下で
 *  **イメージの segment #0 の先頭を esp_app_desc_t として読み**、
 *  bootloader_common_check_efuse_blk_validity() で efuse ブロックリビジョンを
 *  検証する。FMP3 イメージが有効な app_desc を持たないと、そこにあった任意の
 *  バイト列が efuse 要件として読まれて起動が拒否される（S3/P4/C6 で踏んだ既知の罠）。
 *
 *    min_efuse_blk_rev_full = 0      -> IS_FIELD_SET が偽になり min チェックを skip
 *    max_efuse_blk_rev_full = 0xFFFF -> max チェックは必ず通る
 *
 *  ---- C6 との違い: mmu_page_size ----
 *  C6 は `SOC_MMU_PAGE_SIZE_CONFIGURABLE` を定義するので、このフィールドは
 *  esp_image_format.c の該当枝で**実際に読まれる**。**C3 は定義しない**
 *  （esp-idf components/soc/esp32c3/include/soc/soc_caps.h に無い。C6 側には
 *  ある＝実測 2026-09-23）ので、C3 ではこのフィールドは読まれない。
 *  MMU ページは 64KB 固定（components/soc/Kconfig の MMU_PAGE_SIZE_64KB が
 *  `!MMU_PAGE_SIZE_32KB && !MMU_PAGE_SIZE_16KB` で既定 y。16/32KB の既定は
 *  `SOC_MMU_PAGE_SIZE_CONFIGURABLE` を条件に持つので C3 では立たない）。
 *  値は C6 と同じ 0 のままにしておく——読まれないので何でもよいが、
 *  「0 = bootloader の既定に従う」が最も誤解が少ない。
 *
 *  配置は fmp3/target/esp32c3_gcc/esp32c3_xip.ld が `.flash.appdesc` という
 *  **名前**のセクションへ KEEP(*(.appdesc)) で置く。esptool は
 *  `.flash.appdesc` という名前のセクションを segment #0 の先頭へ特別扱いする。
 */
#include <stdint.h>

struct fmp_esp_app_desc {
	uint32_t magic_word;
	uint32_t secure_version;
	uint32_t reserv1[2];
	char     version[32];
	char     project_name[32];
	char     time[16];
	char     date[16];
	char     idf_ver[32];
	uint8_t  app_elf_sha256[32];
	uint16_t min_efuse_blk_rev_full;
	uint16_t max_efuse_blk_rev_full;
	uint8_t  mmu_page_size;
	uint8_t  reserv3[3];
	uint32_t reserv2[18];
};

const struct fmp_esp_app_desc seam_c3_app_desc
	__attribute__((section(".appdesc"), used)) = {
	.magic_word             = 0xABCD5432U,      /* ESP_APP_DESC_MAGIC_WORD */
	.secure_version         = 0U,
	.version                = "FMP3-seam-C3",
	.project_name           = "fmp3_esp32c3",
	.min_efuse_blk_rev_full = 0U,
	.max_efuse_blk_rev_full = 0xFFFFU,
	.mmu_page_size          = 0U,
};
