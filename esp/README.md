# ESP32-S3 FMP3 Wi-Fi bring-up（ゴール後半：Wi-Fiを動かす）

実機テスト（./test）を通した後の第2フェーズ。C3/C6 の先行実装
`~/TOPPERS/ASP3CORE/asp3_esp_idf`（C3は実機WPA2接続まで到達）を雛形にする。

## 現状（着手・進捗・検証済み）
- `lib/esp32s3/`：S3用Wi-Fi blob（libnet80211.a 1.4M / libpp.a 692K / libcore.a）
- `lib/phy_esp32s3/`：libphy.a（PHY較正）
- `adapter/`：C3先行実装のshim一式を取込み・**S3適応済み**
  - esp_shim.c（osi実装959行）：時刻源をtarget_hrt_get_current()へS3化、crypto分離
  - esp_wifi_adapter.c（wifi_osi_funcs_t 約120関数）、esp_shim_libc.c、
    esp_shim_blobglue.c、esp_shim.cfg（CRE_* 47個）
- **検証済み**：S3 HAL全ヘッダ(約24 include)＋FMP3 kernel下でesp_shim.cをコンパイルし、
  残エラーはcfg生成ID(SHIM_SEM*)のみ＝それ以外ゼロ。**シムはS3/FMP3互換を確認**。
  C3固有依存はsystimer/cryptoのみ（移植面は小さい）。
  再現：`build/wifi_test/incflags.txt` のinclude群でコンパイル。

## 残作業（進捗順）
1. ✅ **osi adapter/shimのS3適応**：完了（上記、コンパイル検証済み）。ヘッダ取込みも
   HAL(`asp3_esp_idf/hal/components/`)のS3版で解決済み。
2. **cfg統合**（機械的）：esp_shim.cfg をwifi_scanアプリのcfgからINCLUDEし、
   configure.rbで SHIM_SEM*/MTX*/TSK*/DTQ* を生成。これでesp_shim.cがフルコンパイル可。
3. **S3割込みルーティング**（target固有・要適応）：esp_shim.cfg の CFG_INT/DEF_INH は
   C3(RISC-V CLIC)前提。S3はXtensa割込みモデルのため、WiFi blobが使うCPU割込み線と
   ペリフェラル線の割当て、共通ディスパッチャ登録をS3向けに作り直す。
4. **blobリンク**：libnet80211/libpp/libcore/libphy をLDFLAGSへ。blobが要求するROM関数は
   S3 ROMが提供、libc/os不足分はesp_shim_libc.c＋スタブで補う（未解決シンボルを潰す）。
5. **実機デバッグ（難所）**：`register_chipv7_phy`によるPHY較正、blob内部の未文書レジスタ
   ポーリング停止が予想される（C6未解決、C3も難航後に到達）。JTAG（openocd serial
   XX:XX:XX:XX:40:2C + xtensa-esp32s3-elf-gdb）でblobトレース前提。

## スコープ順序（C3に倣う）
- B-2a：esp_wifi_init成功 + scan（SSID一覧）を実機で確認
- B-2b：WPA2接続（wpa_supplicantビルドが必要）
- 以降：lwipでTCP/IP

## 認証情報
接続先SSID/パスワードは実行時にユーザから受け取り、**リポジトリにコミットしない**。

詳細・移植計画はメモリ `asp3-esp-idf-wifi-reference` / `esp32-s3-phase2-realhw-blockers`。

## 進捗更新2（コンパイル・リンク段階を完全通過、flash XIP要件を特定）
全WiFiソフトスタックがS3/FMP3でコンパイル成功し、リンクで全undefined参照を解決：
- shim全ソース＋HALソース(periph_ctrl/phy_common/phy_init/phy_init_data/
  esp_wifi_regulatory/wifi_init/lib_printf×2)＋esp_event_shim＋wifi_stubs(残シンボル
  スタブ:esp_timer/supplicant/gpio/mesh/crypto)＝全て.o生成
- blob(libnet80211/libpp/libcore/libcoexist/libmesh/libphy)＋ROM ld(esp32s3.rom.*)で
  リンクし、undefined参照ゼロに到達

**最終ブロッカー＝flash XIP未実装**：WiFiコードはIRAMを434KB超過（SRAM 448KBに収まらない）。
C3先行実装はフラッシュXIP(IROM=0x42000000/DROM=0x3C000000、ROMブートローダMMU線形マップ・
Direct Boot・.flash_headerマジック・_flash_entry)で.text/.rodataをフラッシュに置く
(asp3_esp_idf/asp3/target/esp32c3_espidf/esp32c3.ld)。S3も同方式が必要。

### 残作業（確定）
1. **flash XIP対応**：S3用にIROM/DROMフラッシュ領域＋Direct Bootヘッダ＋_flash_entryを
   実装し、.text/.rodataをフラッシュへ、.data/.bss/.iram_attrをSRAMへ配置。ROMがMMUを
   線形設定する前提(C3のesp32c3.ldヘッダ参照)。これでリンクが通る。
2. 軽微：esp_shim_blobglueとwifi_init等の重複シンボル(g_log_level/g_misc_nvs等)整理。
3. リンク後：S3割込みルーティング＋実機PHY較正(register_chipv7_phy)デバッグ。

## 進捗更新3（flash XIPリンカ試作＋実機でROM挙動を確定）
- `target/esp32s3_devkitc_gcc/esp32s3_xip.ld` を試作：.text/.rodataをフラッシュ
  IROM(0x42000000)/DROM(0x3C000000)へ、起動(.iram_boot)/.data/.bssをSRAMへ配置。
  リンク＋esptool elf2image成功（DROM=flash 0x10000, IROM=flash 0x20000、64KB整列、
  IROM/DROM/PADDINGセグメント生成）。
- **実機検証で確定**：このXIPイメージを0x0へ直接焼くと、S3 ROMはesptoolのPADDING
  セグメント(load 0x00000000)を0x0へロードしようとしてクラッシュ（Guru Meditation
  EXCCAUSE=0x1d @0x0）。**S3 ROMは直接ブートでDROM/IROMフラッシュマップ形式を扱えず、
  MMUマップも行わない**。→ flash XIPには (a)ESP-IDF 2nd stage bootloader、または
  (b)SRAMのみをロード対象とする自前スタブ(start.S+flash_cache_init)がフラッシュを
  ROM関数でMMUマップしてからフラッシュ.textへ跳ぶ方式、が必須と実機で確定。
- 方式(b)の要点：ROMロード対象をSRAMセグメントのみに限定（PADDING/DROM/IROMを
  ロードセグメントにしない＝2部構成イメージ：SRAMスタブ＋固定オフセットの生フラッシュ
  .text/.rodata）。スタブがCache_MMU_Init/Cache_Ibus_MMU_Set/Cache_Dbus_MMU_Set/
  Cache_Enable_ICacheでマップ後、フラッシュ.textへ。

## 進捗更新4（0x102根本原因を修正、PHY較正で新たな壁。2026-07-07、別PC）

Windows実機+安定JTAG環境（`docs/environment-setup.md`, `debug/JTAG_DEBUG.md`
追記3）が整ったことで、長らく未解決だった`esp_wifi_init`の0x102を実機デバッグで
根本解決した。

- **0x102(ESP_ERR_INVALID_ARG)修正**：`wifi_stubs.c`の`g_wifi_default_wpa_crypto_funcs`
  スタブが`size`/`version`フィールドを含め全ゼロだったため、blob内`wifi_menuconfig_init`
  の`wpa_crypto_funcs.version==1`検証に失敗していた。該当2フィールドのみ正しい値を
  設定して解決（関数ポインタは未使用のためNULLのまま）。詳細・特定手順は
  `debug/JTAG_DEBUG.md`追記4。
- **新たな壁：PHY較正(`bb_init`)でのハング**。修正後`esp_wifi_init`は成功し、
  `esp_wifi_start`系処理から実際のRF DCオフセットキャリブレーション
  （`bb_init`→...→`ram_iq_est_enable`）まで到達するが、測定結果レジスタが
  恒久的に0でループを抜けられない。電源ドメイン・クロックゲート・BBPLL呼び出し
  順序・関数ポインタテーブルいずれも検証済みで「一見正常」だが未解決。
  詳細・検証済み仮説一覧・次の一手は`debug/JTAG_DEBUG.md`追記5。

### 残作業（更新）
1. ✅ ~~esp_wifi_init成功~~ → **達成**（0x102修正により）。
2. 🔴 **PHY較正(`bb_init`)のハング解消**（現在の最優先ブロッカー）。実ESP-IDFとの
   レジスタ比較トレースが最も確実な次の一手（`debug/JTAG_DEBUG.md`参照）。
3. 上記解決後：esp_wifi_start→scan（SSID一覧表示）で当初のB-2a目標達成。
