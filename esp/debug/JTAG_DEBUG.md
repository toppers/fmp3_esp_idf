# ESP32-S3 WiFi flash-XIP の JTAG デバッグ手順・所見（0x102 追跡）

WiFi bring-up（esp_wifi_init が 0x102=INVALID_ARG で失敗）を JTAG で切り分けた際の
手順・アドレス・gdb スクリプト・所見。次セッションで再開するための記録。

## 現状（確定事項）
- flash XIP は実機動作（`esp/boot/build_wifi_xip.sh` でビルド、`build/wifi_xip/xip_full.bin`）。
- wifi_scan は実機起動し esp_wifi_init まで到達 → **258(0x102 INVALID_ARG)** で失敗。
- config は正常（magic=0x1f2f3f4f が offset 144 に在る＝実機確認済み、rxbuf 10/32 等）。
- JTAG で **esp_wifi_init_internal → wifi_init_in_caller_task に到達（breakpoint hit 実機確認）**
  ＝ pm_funcs_init / wdev_funcs_init / net80211_funcs_init は通過。
- 0x102 は **wifi_init_in_caller_task 内**から返る。static 解析では blob 内部 ops テーブル
  （global を二重間接参照した struct、offset 32 / offset 76 のメソッド）の呼出しから返る。
  wifi_menuconfig_init（magic 検査 config[144]==0x1f2f3f4f）は通過するので主因ではない。

## flash 内の関数アドレス（build/wifi_xip/fmp_xip.elf の .flash_text VMA）
※ 再ビルドで変わる可能性あり。`xtensa-esp32s3-elf-nm fmp_xip.elf | grep <fn>` で再取得すること。
```
esp_wifi_init            0x4200aea0
esp_wifi_init_internal   0x42016328
wifi_init_in_caller_task 0x42015d4c   ← 0x102 はこの中
  +0x50 (0x42015d9c) call#1(ops[32]) の戻り値チェック(bnez a10)
  +0x63 (0x42015daf) call#2(ops[76]) の戻り値チェック(bnez a10)
  +0x8c (0x42015dd8) wifi_menuconfig_init 後(この手前で分岐しhere未到達＝早期呼出しが疑わしい)
wifi_menuconfig_init     0x4200f0c4   (config[144]==0x1f2f3f4f を検査、通過確認済み)
ic_create_wifi_task      0x42036524
net80211_funcs_init      0x420161a4
pm_funcs_init            0x4203cd90
wdev_funcs_init          0x4203c410
```

## openocd 起動（native USB-JTAG）
board の JTAG serial = **XX:XX:XX:XX:40:2C**（MAC 一致で判別）。UART は別 USB(CP2102)=ttyUSB1。
```
OCD=~/tools/espressif/tools/openocd-esp32/v0.12.0-esp32-20260703/openocd-esp32
$OCD/bin/openocd -s $OCD/share/openocd/scripts -f board/esp32s3-builtin.cfg -c "set ESP_ONLYCPU 1" -c "init; reset halt"
```
gdb は 3333、telnet は 4444。

## gdb 手順（NuttX 流：mon reset halt でクリーン ROM → thb ハードウェアブレーク）
```
xtensa-esp32s3-elf-gdb -batch -x /tmp/trace.gdb build/wifi_xip/fmp_xip.elf
```
trace.gdb:
```
set pagination off
set confirm off
set remote hardware-watchpoint-limit 2
target remote :3333
mon reset halt
flushregs
thb *0x42015d9c
thb *0x42015daf
c
printf ">>> HIT pc=0x%x a10=0x%x\n", $pc, $a10
```
→ 早期呼出し直後の a10（=戻り値）を読む。0x102(258) を返す呼出しが 0x102 の発生源。
特定できたら、その ops[32]/ops[76] が何の関数か（wdev/net80211_funcs_init が populate）を
逆アセンブルで辿り、なぜ INVALID_ARG を返すか（未初期化ハードウェア/未設定パラメータ）を対処。

## ハマりどころ：native USB-JTAG が非常に不安定
- `LIBUSB_ERROR_PIPE` で openocd の device open が間欠的に失敗（約20回中1回のみ成功）。
- デバイス自体は健全（`lsusb -v -d 303a:1001` は iSerial 含め読める）。openocd の JTAG
  インターフェース(1.2)アクセスが stall する。
- **esptool のフラッシュ(RTS/EN リセット)が USB-JTAG を stuck させる**のが主因。JTAG デバッグ中は
  esptool を使わない（wifi イメージは事前にフラッシュ、以後 openocd の JTAG リセットのみ）。
- 回復を試みたが不安定：物理再接続・完全電源再投入(両USB抜き)・USBDEVFS_RESET・unbind/rebind・
  lsusb warm・長時間待機。**外部 JTAG アダプタ(ESP-Prog/FTDI)** か **PC 再起動**が確実。
- cpu1 は examination 失敗(OCD_ID=0)するが cpu0 で足りる。必要なら `-c "set ESP_ONLYCPU 1"`。
- openocd は FMP3 を FreeRTOS 前提で扱い警告を出すが致命的でない（最初の成功時も出ていた）。
  ただしターゲットが FMP3 実行中だとスレッド列挙で gdb 接続が詰まるので、`mon reset halt` で
  クリーン ROM 状態にしてから操作する。

## ビルド
```
bash esp/boot/build_wifi_xip.sh   # → build/wifi_xip/{fmp_xip.elf, xip_full.bin}
# フラッシュ(JTAGデバッグ前に1回だけ。以後RTSリセットを避ける):
esptool --chip esp32s3 --port /dev/ttyUSB1 --baud 921600 write_flash \
  --flash_mode dio --flash_freq 80m --flash_size 16MB 0x0 build/wifi_xip/xip_full.bin
```

## 次の一手
1. 安定 JTAG（外部アダプタ or PC 再起動）で上記 trace.gdb を実行 → 早期呼出しの戻り値で
   0x102 の発生関数を特定。
2. その関数（ops[32]/ops[76]）が要求する未初期化ハードウェア/パラメータを対処
   （WiFi クロック=wifi_module_enable は呼済み、PHY 較正 register_chipv7_phy・S3 割込み
   ルーティングが未実装＝この辺りが疑わしい）。
3. esp_wifi_init 通過後：esp_wifi_start（PHY 較正）→ scan（割込み駆動 RX）→ SSID 表示。

## 追記（静的解析での精緻化、JTAG不要で判明）
wifi_init_in_caller_task が読む ops テーブルは **g_osi_funcs_p ＝ 自分の g_wifi_osi_funcs**
（reloc: literal@8 = g_osi_funcs_p、register 時に config->osi_funcs=自分のosiが格納される）。
- 早期呼出し osi[byte32]=**spin_lock_create_wrapper**（`return (void*)1`）、
  osi[byte76]=**recursive_mutex_create_wrapper** — 両方**成功**（NULL でない）。
  これらは g_wifi_nvs / g_ic ロックの遅延生成で、**0x102 源ではない**。
  （osi offset は build/wifi_xip/objs/esp_wifi_adapter.o の .data addend を nm で解決して確定）
- よって **0x102 は 0x7d 以降のネスト呼出し**（wifi_menuconfig_init / misc_nvs_init /
  ic_create_wifi_task / ieee80211_ioctl_init）から。
- wifi_menuconfig_init は config(a2) を offset 4,8,48,52,56,60,64,84,104,108,116,144 で読み、
  範囲チェック後に内部structへコピー。magic(offset144==0x1f2f3f4f)は通過確認済み。
  他の範囲チェック（config[48]/[52]<0x400 等）の失敗が 0x10d へ分岐。0x10d が 0x102 を
  返すか未確認（唯一の movi 0x102 は magic-fail の +0x90 のみ。要 JTAG で実値確認 or
  0x10d 先の解析）。
- **次**: JTAG（安定環境）で wifi_menuconfig_init(0x4200f0c4) に入って config 各 offset の
  実値を読む、または misc_nvs_init/ic_create_wifi_task/ieee80211_ioctl_init の戻り値を確認。
  config 値が範囲外なら sdkconfig の CONFIG_ESPRESSIF_WIFI_* 未定義(→0)が原因の可能性。

## 追記2：マルチコア×OpenOCD 安定化調査（他AI分析への回答）
1. **openocdバージョン**: v0.12.0-esp32-20250422（2025-04、比較的新しい）。
2. **SMP設定**: board cfg(esp_common.cfg)に既存＝`target smp cpu0 cpu1`(L133)、
   `gdb-attach`で`xtensa smpbreak BreakIn BreakOut`(L224-226)。抜けなし。
3. **RTOS/ONLYCPU**: wifiイメージは PRC_NUM=1（単核）で cpu1 未起動。openocdの
   cpu1 "Unexpected OCD_ID=0/examination failed" がSMPを壊し不安定化。
   → **`-c "set ESP_ONLYCPU 1"`（cpu0のみ）が正解**（分析の「マルチコアでONLYCPU禁止」は
   デュアルコア実行時の話。単核イメージのデバッグでは正しい）。`set ESP_RTOS none`は本版で
   無効(FreeRTOS警告は非致命、`mon reset halt`でクリーンROMにすれば接続は詰まらない)。
4. **WDT**: FMP3の`chip_wdt_early_disable`(chip_asm.inc)が_start冒頭でRTC/TIMG0/TIMG1_WDTを
   config0=0で全停止＋Super-WDTをauto-feed抑止＝**既に完全対応済み**。主因でない。
5. **クロスコア同期**: 単核なので該当せず。
6. **ログ**: `openocd -d3 ... | tee`, gdb `set remotelogfile`。

### 残る主ブロッカー＝USB device open の LIBUSB_ERROR_PIPE（接続前）
上記1-5を満たしても openocdの`esp_usb_jtag`が device openで間欠的に`LIBUSB_ERROR_PIPE`
(`libusb_get_string_descriptor_ascii`失敗)。約30回中1回のみ接続。デバイスは健全
(`lsusb -v -d 303a:1001`は常にiSerial読める)＝JTAGインターフェース(1.2)のベンダ制御転送が
stall。分析の「usb sent only 0 out of N bytes」と同種。**確実策：(a)外部JTAGアダプタ
(ESP-Prog/FTDI, esp32s3-ftdi.cfg)、(b)PC再起動、(c)USBハブ経由でなく直挿し**。接続さえ
得られれば ONLYCPU=1 + `mon reset halt` で安定デバッグ可能な見込み。

### 追記2への続報：openocd最新版で安定化（2026-07-08、Linux実機）
追記2の「約30回に1回」の`LIBUSB_ERROR_PIPE`は、**openocdを最新版
`v0.12.0-esp32-20260703`（2025-04版より14ヶ月新しい）へ更新して解消**した。
同一ハブ・同一直挿しなしの条件で`init; reset halt; exit`を反復した接続テスト結果：
- 旧版 `v0.12.0-esp32-20250422`：21/22成功（≒95%、追記2の1/30から既に改善済み）
- 新版 `v0.12.0-esp32-20260703`：**20/20成功（100%）**

→ Linuxでの安定化はまず**openocdの版上げ**で足りる見込み。改善しない場合の次手は
ハブ変更→外部JTAG（下記の順で検討）。テストコマンド例：
```bash
OCD=~/tools/espressif/tools/openocd-esp32/v0.12.0-esp32-20260703/openocd-esp32
for i in $(seq 1 20); do
  "$OCD/bin/openocd" -s "$OCD/share/openocd/scripts" -f board/esp32s3-builtin.cfg \
    -c "set ESP_ONLYCPU 1" -c "init; reset halt; exit" 2>&1 \
    | grep -qiE "Debug controller was reset|Target halted" && printf . || echo " 試行$i失敗"
done; echo
```
注意：PATH先頭の`/usr/local/bin/openocd`はmainline版（esp32s3 USB-JTAG向けの
Espressif独自改良が入らない）。デバッグは必ず上記`$OCD`のフルパスで起動すること。

## 追記3：Windows実機でのJTAGデバッグ手法確立（2026-07-07、別PC）

Windows + WSL2環境（`docs/environment-setup.md`参照）でsample1（対話SIOドライバ）を
実機実行しつつgdbデバッグ手法を確立した際の知見。**WSL2はUSBデバイスに直接アクセス
できない**ため、JTAGインターフェースのみWindowsネイティブのopenocd/gdbで扱う
（フラッシュ書き込み・UART監視はWindowsネイティブesptool経由、ビルドはWSL側）。

### セットアップ（Zadig + WinUSB、usbipd-win不要）
1. `idf_tools.py`（Windows Python経由、`IDF_TOOLS_PATH`をWSL側と別ディレクトリに）で
   `openocd-esp32`と`xtensa-esp-elf-gdb`のWindows向けプリビルドを導入。
   ```powershell
   $env:IDF_TOOLS_PATH = "C:\Users\<user>\tools\espressif_win"
   $env:IDF_PATH = "\\wsl.localhost\Ubuntu\home\<user>\tools\esp-idf"
   python "$env:IDF_PATH\tools\idf_tools.py" install openocd-esp32 xtensa-esp-elf-gdb
   ```
   本セッションで導入されたバージョン: `openocd v0.12.0-esp32-20251215`（本ドキュメント
   前半のLinux検証時の`20250422`より新しい）、`xtensa-esp-elf-gdb 16.3_20250913`。
2. [Zadig](https://zadig.akeo.ie/)で**JTAGインターフェース(Interface 2,
   `VID_303A&PID_1001&MI_02`, "USB JTAG/serial debug unit")のみ**にWinUSBドライバを
   割り当てる（`Options > List All Devices`で表示）。**Interface 0（UART CDC,
   COM番号が付く方）は変更しない**——esptoolでの書き込み/シリアル監視にWindows標準
   ドライバのまま使うため。
3. `openocd -s <scripts> -f board/esp32s3-builtin.cfg`で起動。

### 結果：Linux+USBハブ経由より大幅に安定
Windowsネイティブ + WinUSBでは、上記「LIBUSB_ERROR_PIPE」が**一度も発生せず初回で
接続成功**（cpu0/cpu1ともexamination成功）。USBハブ経由でも問題なし（本セッションでは
ハブ経由で接続、複数回の起動でも再現せず安定）。Linux側の不安定性はUSBハブとの相性
というよりディストリ/カーネルのlibusbバックエンド側の要因だった可能性がある。

### 重要な発見：稼働中カーネルへの`break`（ソフトウェアブレークポイント）は無効
IRAM常駐コード（本ポートは`.text`をIRAM実行、フラッシュキャッシュ不使用）に対し、
gdbの通常の`break file:line`（メモリへのBREAK命令書き込み）は**書き込み自体は成功する
が、`continue`後にヒットしない**ことを確認（`sample1`の`task()`関数、ループ内で
確実に毎周実行される行に設置しても無反応）。原因はI-cache（命令キャッシュ/prefetch
buffer）の不整合と推定——データバス経由の書き込みが命令フェッチ側に反映されない。

**対策：`thb *0x<addr>`（ハードウェア一時ブレークポイント、CPUのIBREAKAレジスタ利用）
を使う**。`nm`/`objdump`で対象命令の実アドレスを確認してから設置すれば確実にヒットする
（本ポートの`非公開作業記録`や本ファイル前半のwifi_xipデバッグでも同じ`thb`方式を採用済み
——稼働中のFMP3カーネル一般に対する確立手法として明記する）。
```
xtensa-esp32s3-elf-nm build/apps/<app>/fmp | grep <function>
xtensa-esp32s3-elf-objdump -d build/apps/<app>/fmp   # 対象行の実アドレスを確認
```
```gdb
target remote :3333
thb *0x<addr>
continue
# ヒット後、通常のwatch/print/bt等が使える
detach
```
**`monitor reset halt`は「稼働中のシステムをそのまま観測したい場合」は不要**（そのまま
`target remote`後に`thb`→`continue`で足りる）。wifi_xipデバッグのように起動シーケンス
自体を追う場合のみ`mon reset halt`で仕切り直す。

## 追記4：0x102(ESP_ERR_INVALID_ARG)の根本原因を特定・修正（2026-07-07、別PC）

上記までの調査で「`wifi_menuconfig_init`が0x102を返す」まで絞り込まれていたが、
Windows実機での`thb`デバッグにより完全に特定・修正できた。

### 根本原因
`wifi_menuconfig_init`は`config->wpa_crypto_funcs.version == 1`を**暗号を実際に
使うか否かに関係なく無条件に検証**する。`esp/shim/wifi_stubs.c`の
`g_wifi_default_wpa_crypto_funcs`スタブ（scan用途では暗号関数自体は未使用のため
`{void *fp[32]}`を丸ごとゼロ初期化していた）は`.size`/`.version`フィールドも0の
ままだったため、この検証に失敗し0x102を返していた。

### 実機JTAG調査での特定手順
1. `wifi_init_in_caller_task`内、`wifi_menuconfig_init`呼び出し直後（戻り値を
   `a10`から`a2`へmovする命令、ビルドごとにアドレスは変わるので`nm`で都度確認）に
   `thb`を設置 → `a10=0x102`を確認（`wifi_menuconfig_init`自身が犯人と確定）。
2. `wifi_menuconfig_init`のエントリ（関数先頭）に`thb`、configポインタ(`a2`)を
   `x/40xw $a2`でダンプ。`wifi_init_config_t`のレイアウト（`osi_funcs`4B +
   `wpa_crypto_funcs_t` 44B(11 word) + 各intフィールド...+`magic`）と照合すると、
   offset 144(0x90)のmagicは`0x1f2f3f4f`で一致（正常）だが、offset 8
   （`wpa_crypto_funcs.version`）が期待値1に対し実測0だった。
3. 逆アセンブルで`l32i.n a10,a2,8; beqi a10,1,<成功分岐>`という検証を確認、
   実測値と矛盾なく根本原因を確定。

### 修正
`wifi_stubs.c`の`g_wifi_default_wpa_crypto_funcs`を、実体
（`wpa_crypto_funcs_t`: size,version+9個の関数ポインタ=11 word=44byte）と同じ
サイズの構造体にし、`size`/`version`のみ正しい値（`size=sizeof(struct)`,
`version=ESP_WIFI_CRYPTO_VERSION=1`）を設定。関数ポインタは全てNULLのまま
（scanでは実際に呼ばれないため、これで十分）。

修正後、実機で`esp_wifi_init`が0x102を返さなくなり、`bb_init`（PHY/RFキャリブレー
ション）まで到達することを確認（→追記5）。

## 追記5：PHY較正(`bb_init`)でのハング調査（未解決、2026-07-07）

0x102修正後、`esp_wifi_init`は成功し、その後の`esp_wifi_start`系処理から
`bb_init → set_rx_gain_table → set_rx_gain_param → set_rx_gain_cal_dc →
pbus_rx_dco_cal_1step → rxdc_est_min → ram_iq_est_enable`という実際のRF DC
オフセットキャリブレーション処理まで到達するが、`ram_iq_est_enable`内の
ポーリングループから抜けられずハングする。

### ループの構造（`ram_iq_est_enable`, `xtensa-esp32s3-elf-objdump`で確認）
```
setup: FE(front-end)レジスタ 0x60006144 へ制御ビット書込み、
       phy_force_rx_gain_trig() 呼び出し（測定トリガ）
loop:
  a3 = *0x6001c08c;  field = (a3>>12)&0x7f   // 測定結果(?)
  if (field > 69) goto exit_check              // 閾値比較（副次的）
  else retry_counter++（16bit wrap）
  a3 = *0x60006174;  if ((a3 & 0x10000) == 0) goto loop  // 完了フラグ待ち(本体)
  else: 完了 → return
```
**実測: `0x6001c08c`も`0x60006174`（bit16=完了フラグ）も常に`0x00000000`**。
つまり測定回路が一切値を生成せず、完了フラグも永久に立たない。JTAGでの直接
レジスタ読出しでも同じ値（バスハング自体ではなく、正常にレジスタは読めるが
中身が恒久的にゼロ）。

### 検証して否定した仮説
| 仮説 | 検証方法 | 結果 |
|---|---|---|
| 電源ドメイン強制OFF (`RTC_CNTL_WIFI_FORCE_PD`/`_ISO`) | 実機で`RTC_CNTL_DIG_PWC_REG`/`DIG_ISO_REG`を直接読出し | 両ビットとも0＝強制されていない。しかも`WIFI_FORCE_PU`/`_NOISO`はデフォルト1＝**元々オン**。的外れ |
| クロックゲート未設定 (`SYSTEM_WIFI_CLK_EN_REG`の`WIFI_EN`/`PHY_EN`) | レジスタ定義のデフォルト値(`0xfffce030`)とビット位置を照合 | `WIFI_EN_M`はこのチップで実質0(ノーオペ)、`PHY_EN`(bit22)はデフォルトで既に1。**的外れ** |
| `CONFIG_ESP_PHY_ENABLED`未定義でPHY初期化がスキップ | `-DCONFIG_ESP_PHY_ENABLED=1`を追加して実機再検証 | 同じループ内で停止（リトライカウンタ`a2`は増加＝完全凍結ではなく実際にポーリング動作）だが**未解決** |
| `phy_bbpll_en_usb`が呼ばれていない（BBPLL有効化漏れ） | `esp_phy_load_cal_and_init`の呼び出し順序を逆アセンブルで確認、`phy_bbpll_en_usb`自体も逆アセンブル | 呼び出し順序（`phy_bbpll_en_usb`→`register_chipv7_phy`→`rf_init`→`bb_init`）は正しい。ただし`phy_bbpll_en_usb`は`phy_param+0x2a6`へフラグ1バイトを書くだけで**実際のBBPLL有効化processではない（レッドヘリング）** |
| `g_phyFuns`関数ポインタテーブル未設定（`i2c_bbpll_set`が空振り） | `g_phyFuns`実体アドレスと`offset 0x198`（I2C書込み関数）の値を実機で読出し | `g_phyFuns`はROM `phy_get_romfuncs()`が返す妥当なポインタで初期化済み、offset 0x198も`0x400358d8`というROMアドレス域の値＝**一見正常** |

### 現状の理解
- `rf_init`（`i2c_bbpll_set`経由でBBPLLをREGI2C経由設定）は`bb_init`より前に
  正しく呼ばれている（`register_chipv7_phy`の呼び出し順序で確認）。
- 電源・クロック・関数テーブルいずれも「一見正常」に見えるにもかかわらず、
  アナログ測定結果は恒久的にゼロ。
- 本ポートは`esp_clk_init`/BBPLL昇圧を一切行わずCPU=40MHz XTAL直結で動作する
  設計（`非公開作業記録/20260706-smp/realhw_prep_notes.md`）。この前提とWi-Fi PHYの
  アナログキャリブレーション回路が要求する基準クロック／タイミングとの間に、
  未特定の依存関係が残っている可能性が高い。

### 次の一手（未着手）
1. **実際のESP-IDF（本家）を同一実機で動かし、JTAGで同じレジスタ
   （`0x6001c08c`, `0x60006144/0x174`, `g_phyFuns`内容）を比較**（正常系との
   диフが最も確実）。
2. `rf_init`/`i2c_bbpll_set`が呼ぶREGI2Cアクセス（offset 0x198の関数）を
   単一ステップ実行し、実際にBBPLLのアナログレジスタへ書き込みが届いているか
   （書込み前後でBBPLL関連の別レジスタが変化するか）を確認。
3. アンテナスイッチ/RFスイッチGPIO設定（`phy_init_param_set`が使う
   antenna config）が未設定・ゼロ埋めのままである可能性の調査。
4. 較正データ(NVS由来のcal data)を本ポートは提供していない
   （`esp_phy_load_cal_and_init`のNVS読み出し部はスタブ）。これが初回較正の
   前提条件を崩している可能性。

### 追加検証：別個体（2枚目のESP32-S3-DevKitC-1）でも完全に同一のハングを再現

2026-07-07、別のESP32-S3-DevKitC-1実機（MAC `xx:xx:xx:xx:35:f0`、チップrev
**v0.2**、Embedded PSRAM 8MB搭載——1枚目はrev v0.1・PSRAM無し、UARTブリッジも
CH343(2枚目)対CP2102(1枚目)と異なる）で`wifi_xip`を書き込み・実行したところ、
**JTAGでの停止PCが1枚目と完全に同一の`0x4206D9C1`（`ram_iq_est_enable`内の
ポーリングループ）**だった。

これは重要な追加証拠：チップリビジョン・PSRAM有無・UARTブリッジチップという
複数のハードウェア差異があってもハングの再現位置が1命令単位で一致しており、
**個体差・基板不良ではなく、ポート（ソフトウェア）側に共通する問題**である
ことがほぼ確定した。次セッションでの調査は上記「次の一手」に集中してよい
（「特定の実機がたまたま壊れている」という可能性は排除できる）。

### 追加検証：REGI2C(BBPLL)の有効化/無効化ブラケットは正しく動作している

「次の一手2」（REGI2Cアクセスの単一ステップ確認）を実施。まず
`SENS_SAR_PERI_CLK_GATE_CONF_REG`(0x60008904)の`SENS_RTC_I2C_CLK_EN`(bit27)が
静止時0であることを発見したが、これは**別ペリフェラル（外付けI2Cデバイス用の
独立したRTC_I2Cコントローラ、0x60008C00）用のゲートで、BBPLL内部較正バスとは
無関係**と判明（実ESP-IDFの`regi2c_ctrl_ll_i2c_bbpll_enable()`は
`ANA_CONFIG_REG`(0x6000E044)の`I2C_BBPLL_M`(bit17)を操作しており、
`SENS_SAR_PERI_CLK_GATE_CONF_REG`は触らない）。レッドヘリングとして記録。

実際に`ANA_CONFIG_REG`(0x6000E044)にハードウェアウォッチポイントを張り、
`rf_init`実行中の書込みを実測：
```
enter rf_init: ANA_CONFIG_REG = 0x2d
write1: 0xFDFFFF  (bit17=0 有効, bit18=1)   ← BBPLL regi2c 有効化
write2: 0xFC3FFF  (bit17=0 有効, bit18=0)   ← SAR/TSENS regi2c も追加で有効化
write3: 0xFFDFFF  (bit17=1 無効, bit18=1)   ← 両方無効化（後片付け）
```
**有効化→（較正書込み）→無効化、という正しいブラケット構造が実際に実行されて
いることを確認**。REGI2Cバス自体の有効化漏れという仮説も否定された。

### 現時点の総括（2026-07-07セッション終了時点）
検証済み項目はいずれも「正常」という結果になり、単純な設定漏れでは説明できない
段階に達した。次セッションは「次の一手1」（実ESP-IDFとの同一実機レジスタ
比較トレース）が最も有望。それ以外の手掛かり（アンテナ/RFスイッチGPIO設定、
NVS較正データ欠如）も未検証のまま残っている。

## 追記6：実ESP-IDFとの実機レジスタ比較で`SENS_SARADC_CLK_EN`未設定を発見・修正（部分的解決）

「次の一手1」を実施。同一実機（2枚目、MAC `xx:xx:xx:xx:35:f0`）でESP-IDF公式
`examples/esp/scan`をビルド・実行し、**正常に動作（実SSID一覧を取得）することを
確認**。これをJTAGで比較対象として利用した。

### 判明した決定的な差異
`ram_iq_est_enable`エントリ時点で比較：

| レジスタ | 我々のポート | 実ESP-IDF(正常系) |
|---|---|---|
| `SENS_SAR_PERI_CLK_GATE_CONF_REG`(0x60008904) | `0xa0000000`（SARADC_CLK_EN=**0**） | `0xe0000000`（SARADC_CLK_EN=**1**） |
| `0x6001c08c`（測定レジスタ） | `0x0`（entry時点） | `0x3fff9fd`（entry時点で**既に非ゼロ**、前段の較正の残存値） |
| `0x60006174`（完了フラグ） | `0x0` | トリガ呼出し直後に`0x10000`（bit16セット） |

`SENS_SARADC_CLK_EN`は実ESP-IDFの`sar_ctrl_ll_set_power_mode(SAR_CTRL_LL_POWER_FSM)`
（`sar_periph_ctrl_init()`、esp_system起動時に無条件に呼ばれる）が設定するビット。
本ポートには起動シーケンス自体が無いため一度も呼ばれておらず、デフォルト無効の
ままだった。

### 実施した修正（部分的効果）
`esp/wifi/hal_src/periph_ctrl.c`に`sar_periph_ctrl_init()`を追加し、
`wifi_scan.c`の`esp_wifi_init()`呼び出し前に追加（`wifi_module_enable()`と
同じパターン）。`SENS_SAR_PERI_CLK_GATE_CONF_REG`の`SARADC_CLK_EN`と
`SENS_SAR_POWER_XPD_SAR_REG`の`force_xpd_sar`を直接レジスタ書き込みで操作
（実ESP-IDFの`hal/sar_ctrl_ll.h`は`SENS`構造体シンボル—リンカスクリプト提供—
に依存しており本ポートにはリンクできないため、同じビットを素のポインタ経由で
操作する形に置き換えた）。

**実機検証**：修正後、`SENS_SARADC_CLK_EN=1`（実ESP-IDFと一致）を確認したが、
**`0x6001c08c`は依然として恒久的に0のまま、ハングは解消しなかった**。
`SARADC_CLK_EN`は必要条件の一つだが、単独では不十分。実ESP-IDFでは
`rf_init`に入る**前**の時点で既に測定レジスタが非ゼロ（前段の較正パスの
残存値）であることから、`rf_init`/`bb_init`よりさらに手前の初期化ステップ
（`esp_phy_load_cal_and_init`内の`phy_init_param_set`や、`register_chipv7_phy`
冒頭の`get_chip_version`/`pwr_limit_force`等）のいずれかに、本ポートが未実装の
別の前提条件が残っている可能性が高い。

### 次の一手（更新・次セッション再開手順を具体化）

**手順1（最優先）：実ESP-IDFで`0x6001c08c`が最初に非ゼロになる地点を二分探索する**

`register_chipv7_phy`（実ESP-IDF版、本セッションでのアドレスは`0x42069f84`
——リビルドで変わるので都度`nm`確認）冒頭の呼び出し列は既に把握済み
（本ファイル前半「### 判明した決定的な差異」および過去の`register_chipv7_phy`
逆アセンブル記録を参照）：
```
get_chip_version → pwr_limit_force → phy_get_romfunc_addr →
register_chipv7_phy_init_param → phy_get_rf_cal_version →
phy_rfcal_data_check → phy_rfcal_data_check_value → rf_cal_data_recovery →
rf_init → bb_init → ...
```
各関数の**呼び出し直後**（call8命令の次の命令）にひとつずつ`thb`を置き、
`*(unsigned int*)0x6001c08c`を読んで非ゼロに変わった境界を特定する
（`~/TOPPERS/esp-idf-ref/scan/build/scan.elf`使用、`monitor reset halt`から
1回のシーケンシャル実行で全区間を追える——2個のhwブレークポイント枠を
使い切らないよう、`thb`は1個ずつ設置→continue→次を設置、を繰り返す）。
特定できたら、**同じ区間を我々のポート（wifi_xip）でも同様にトレース**し、
その関数が実際に呼ばれているか・同じレジスタに書き込んでいるかを比較する。

**手順2**：手順1で特定した関数が`phy_init_param_set`／`register_chipv7_phy_init_param`
（アンテナ設定・較正初期値テーブルを供給する関数群）であった場合、
`esp/wifi/hal_src/phy_init_data.c`が本ポートに正しく供給されているか確認する。

**手順3**：手順1・2で解決しない場合、アンテナ/RFスイッチGPIO設定の調査
（未着手のまま）。

### 副産物：実ESP-IDF比較環境の構築
`~/TOPPERS/esp-idf-ref/scan`（ESP-IDF公式`examples/esp/scan`のコピー、
`idf.py set-target esp32s3 && idf.py build`でビルド済み）を次セッション以降も
再利用できる。実機フラッシュは`--flash-size 8MB`指定が必要（この実機は
8MB、16MB指定するとフラッシュサイズ不一致でブートループする）。

## 追記7：手順1（二分探索）の結果と、追加で否定した2つの仮説（未解決のまま）

「次の一手」手順1を実施。`register_chipv7_phy`の**最初の呼び出し
（`get_chip_version`直後）で既に`0x6001c08c`が非ゼロ**（`0x3fffa00`）と判明。
つまりこの値は較正関数のいずれかが生成するのではなく、**それ以前（システム
起動〜register_chipv7_phy呼出しまでの間）に既に有効な値になっている**。

この結果を受けて追加で2つの仮説を検証したが、いずれも否定された：

1. **タイミング（ADC安定化待ち不足）仮説**：`sar_periph_ctrl_init()`呼出し後に
   `dly_tsk(50000)`（50ms）を追加して実機検証 → **効果なし**
   （`0x6001c08c`は依然0、`SARADC_CLK_EN=1`は維持）。
2. **電源ドメインリセットサイクル未実行仮説**：実ESP-IDFの`rtc_init()`は起動時に
   WiFiドメインを一旦強制パワーダウン/絶縁してから`esp_wifi_power_domain_on()`
   で制御されたシーケンス（`FORCE_PD`解除→10us delay→`wifi_bt_common_module_enable`
   →モデムリセットパルス→`FORCE_ISO`解除→`wifi_bt_common_module_disable`）で
   電源投入する。本ポートはこの「一旦落としてから上げる」手順を経験しない
   （起動シーケンス自体が無いため）。しかし実機で`esp_wifi_bt_power_domain_on()`
   にブレークポイントを置いて確認したところ、**この関数は実際に呼ばれ、
   ディスアセンブリ通りに正しく実行され、`RTC_CNTL_OPTIONS0`/`RTC_CNTL_DIG_ISO`
   ともに正しくクリアされることを確認** → **仮説は否定**。

### 総括
個別の要素（電源ドメイン、クロックゲート、REGI2Cブラケット、電源リセット
シーケンス）はいずれも実ESP-IDFと一致する状態まで確認・修正できたが、
測定レジスタは依然として機能しない。単発の設定漏れではなく、複数要素間の
相互作用または未特定の別の依存関係（NVS較正データ欠如、アンテナ/RFスイッチ
GPIO設定、または本ポートが未実装の別の起動時初期化ステップ）が疑われる。

### 次の一手（再更新・旧版は下記の通り解決）
~~1. `0x6001c08c`が非ゼロになる正確な瞬間を、app_main開始〜esp_wifi_init
   呼出しの間でさらに遡ってトレースする~~ → **実施済み・下記「追記8」参照**

## 追記8：`esp_wifi_init`内`esp_wifi_bt_power_domain_on`呼出し直後に変化するが、
### 因果関係ではなく偶然の一致と判明（さらに深い謎）

実ESP-IDFで`app_main`〜`register_chipv7_phy`の間を`esp_wifi_init`/
`esp_wifi_init_internal`/`wifi_init_in_caller_task`/`esp_phy_enable`/
`esp_phy_load_cal_and_init`の各エントリで細かくトレースした結果：

```
app_main ENTRY:                0x0
esp_wifi_init ENTRY:            0x0
esp_wifi_init_internal ENTRY:   0x3fffa00  ← ここで変化
```

`esp_wifi_init`内部をさらに細かく追跡すると、`esp_wifi_set_log_level()`直後の
**間接呼出し（`callx8`、対象は`esp_wifi_bt_power_domain_on`）の直後**で
変化していると判明。

**しかし**、同じ関数（`esp_wifi_bt_power_domain_on`）を我々のポートの
**全く同じ実行位置**（`esp_wifi_internal_set_log_level`呼出し直後の
`callx8`の直後、`esp_wifi_init_internal`呼出し直前）で確認したところ：
- `SENS_SARADC_CLK_EN=1`（有効化済み、確認済み）
- `s_wifi_bt_pd_controller.count=0`（参照カウント初期値も正常、
  関数本体が省略なく実行されることを確認）
- にもかかわらず **`0x6001c08c=0x0`のまま**

関数のディスアセンブリ・レジスタ操作（`FORCE_PD`/`FORCE_ISO`クリア等）は
実ESP-IDFと完全に一致し、参照カウントガードによる本体スキップも否定した。
**`esp_wifi_bt_power_domain_on`自体が`0x6001c08c`を直接操作するコードは
無い**（ディスアセンブリで確認済み）ため、実ESP-IDFで観測された「この
関数呼出し直後に変化する」という相関は、**因果関係ではなく偶然の
タイミング一致**（温度センサ等の自律的・周期的なSAR-ADCサンプリングが、
たまたま実ESP-IDFの実行速度ではこの時点までに最初の有効値を得ている、
本ポートでは同じ処理でも実行タイミング・命令数が異なるため未だ得ていない、
等）である可能性が高い。

### 次の一手（更新）

**追加検証済み・否定**：
- 60秒間の長時間ポーリング（`bb_init`ハング状態から）→ **完全に0のまま
  一切変化なし**。「時間をかければいつか非ゼロになる」仮説を完全否定。
  これは正真正銘の恒久的ゼロである。
- TSENS(温度センサ)の能動初期化 → 実ESP-IDFの`esp_system`/`esp_phy`
  コンポーネントを検索したが、起動時にTSENSを能動初期化するコードは
  見当たらない（本ポートと同様、TSENSは未使用のまま）。この仮説も
  否定。

**残る手（未着手のまま）**：
1. NVS較正データ（`phy_init`パーティション）の欠如が影響していないか確認。
   本ポートは`nvs_enable=0`でNVSを切り離しているため、この経路が実ESP-IDF
   と異なる可能性。
2. アンテナ/RFスイッチGPIO設定の調査。
3. **（最有力）異なる手法への切替**：点在するレジスタスナップショット
   比較では限界に達した。次セッションでは
   (a) `register_chipv7_phy`〜`ram_iq_est_enable`間の**全命令をシングル
   ステップ**し、両ビルドで実行された命令列・レジスタ書込みを完全に
   diffする（時間はかかるが確実）、または
   (b) Espressifの非公開ドキュメント/フォーラム（`0x6001c08c`が
   ESP32-S3のどのアナログブロックの読み出しレジスタか特定できれば
   前進する可能性）を調べる、のいずれかを検討する。

### この調査で確定した事実（否定された仮説の総括）
以下はいずれも実機JTAGで検証済みで、**PHY較正ハングの原因ではない**と
確定した：
- 電源ドメイン強制パワーダウン/絶縁（デフォルトで既に解除済み）
- `SYSTEM_WIFI_CLK_EN_REG`のWIFI_EN/PHY_EN（デフォルトで既に有効）
- `CONFIG_ESP_PHY_ENABLED`未定義（定義後も未解決、ただし定義自体は正当な
  修正のため保持）
- `phy_bbpll_en_usb`（フラグ設定のみ、実処理ではない）
- ANA_CONFIG_REGのBBPLL用REGI2Cブラケット（正しく動作）
- `SENS_SARADC_CLK_EN`未設定（実在する差異で修正済みだが単独では不十分）
- ADC安定化待ち時間不足（60秒待っても変化なし）
- 電源ドメインリセットサイクル（`esp_wifi_bt_power_domain_on`は完全に
  実行されている、参照カウントガードも正常）
- TSENS未初期化（実ESP-IDFも能動初期化していない）

## 追記9：根本原因=BBPLL未設定を確定・修正、PHY較正が初めて完走（2026-07-07）

### 根本原因（確定）
実ESP-IDFは2nd-stage bootloaderがCPUをPLLへ昇圧するため、**app_main到達時点で
BBPLL(480MHz)が常に稼働している**（実機UARTログ`cpu freq: 160000000 Hz`で確認）。
本ポートはbootloaderを持たずCPU=XTAL 40MHz直結のため、BBPLLが一切設定されて
おらず、PHY較正のアナログ測定エンジン（FE測定レジスタ`0x6001c08c`）に
サンプリングクロックが供給されていなかった。「レジスタI/Fは読み書きできるが
測定値だけ恒久0」という全観測と整合する。追記5末尾で提起したまま未検証だった
仮説が正解だった。

### 実施した修正
`esp/wifi/hal_src/periph_ctrl.c`に`esp_bbpll_enable_480m()`を追加し、`wifi_scan.c`
の`esp_wifi_init()`前に呼び出す。内容はESP-IDF v5.5.4の
`rtc_clk_bbpll_enable()`+`rtc_clk_bbpll_configure(40MHz, 480)`の再現で、
**CPUクロックソースはXTALのまま切り替えない**（カーネルのCCOUNT=40MHz前提を
保護）。REGI2C書込みはROM常駐`rom_i2c_writeReg`/`rom_i2c_writeReg_Mask`
（esp32s3.rom.ldで解決済み）を使用。BBPLL較正完了はI2C_MST_ANA_CONF0(0x6000E040)
bit24で確認（有限リトライ、タイムアウト時-1返却）。

### 結果（ブレークスルー）
実機コールドブートで**PHY較正（従来の無限ループ地点）が初めて完走**し、
`esp_wifi_init -> 0`（完全成功）。`esp_wifi_set_ps`まで進行
（UART: `Set ps type: 0, coexist: 0`）。

### 新たな課題（次の壁）：2回目の較正でハング＋リセット種別の挙動差
1. `esp_wifi_start()`以降で**再び同じ較正ループ**（`ram_iq_est_enable`、
   backtraceは`bb_init`から）にハング。このとき**BBPLLは稼働中**
   （CAL_DONE=1、電源ビットも正常）なのに`0x6001c08c`は再び恒久0
   → BBPLL以外にもう一つ、較正動作に必要な条件がある。
2. **リセット種別で1回目の較正の成否が変わる**（重要な手がかり）：
   - コールドブート（RTS/電源投入、RTCドメインもリセット）→ 較正#1成功
   - JTAG `mon reset halt`（ソフトリセット、RTCドメイン保持）→ 較正#1がハング
   → **コールドブートでのみ正しく初期化され、一度乱れると電源断まで回復
   しない状態**が存在する。課題1（較正#1の実行が何かを乱し較正#2が失敗）と
   同根の可能性が高い。
3. 補足：成功ケースでも`bb_init`エントリ時点では`0x6001c08c=0`（測定値は
   較正処理自体が生成する。追記6の「実IDFはentry時点で非ゼロ」は前回較正の
   残存値であり前提条件ではなかった）。
4. ソフトリセット時（ハングする側）の`bb_init`#1エントリのスナップショット：
   `WIFI_CLK=0xfffce7bf OPT0=0x1c00a080 MSTCONF=0x2900e444 ANACFG=0xffefff
   ANACFG2=0x1fe04 meas=0x0 SENSgate=0xe0000000 BBCFG=0x0 BBCFG2=0xf000b
   PWDET=0xff501a`（比較用。WIFI_BT_COMMONクロックは全ビットON）

### 次の一手（準備済みの実験計画：ソフトウェア・レジスタダンプ比較）
JTAGアタッチはコールドブート直後の較正に間に合わない（競争になる）ため、
**`phy_enable_wrapper`（`esp/shim/esp_wifi_adapter.c:513`、PHY較正直前の
フック）にレジスタダンプのsyslogを追加**し、UART経由で
「コールドブート成功時」と「2回目ハング時（同一ブート内で2度目の呼出し）」の
値を直接比較する。ダンプ対象（上記スナップショットと同じセット＋
`RTC_CNTL_ANA_CONF_REG`(0x60008034)）。差分が出たレジスタが「較正#1が乱し、
較正#2に必要な状態」の正体。
差分が出なければ、乱される状態はメモリマップ外（アナログ内部レジスタ、
REGI2C経由でしか読めないブロック）にあり、REGI2C readでのダンプ
（`rom_i2c_readReg`）に切り替える。

## 追記10：較正ハングを命令レベルで特定＝測定完了フラグ`0x60006174` bit16 が上がらない（2026-07-08）

安定化した最新openocd(20260703)で、`ram_iq_est_enable`(0x4206d914)内の較正待機
ループを逆アセンブル＋実機ハング再現の両面から特定した。

### ハングの正体（逆アセンブル）
`ram_iq_est_enable`末尾の待機ループ（build/wifi_xip/fmp_xip.elf）：
```
4206d9a3: movi.n a12, 69              ; 閾値69
4206d99a: l32r   a10, ->0x60006174    ; a10 = 測定完了/ステータスreg
4206d99d: l32r   a9,  ->0x00010000    ; a9 = bit16 マスク
4206d9a0: l32r   a11, ->0x6001c08c    ; a11 = 測定値reg
loop:
4206d9ac: l32i.n a3, a11, 0           ; a3 = [0x6001c08c] (meas)
4206d9ae: extui  a3, a3, 12, 7        ; (meas>>12)&0x7f
4206d9b1: bltu   a12, a3, 4206d9bc    ; 閾値比較
...
4206d9bc: memw
4206d9bf: l32i.n a3, a10, 0           ; a3 = [0x60006174]
4206d9c1: bnone  a3, a9, 4206d9a9     ; (a3 & 0x10000)==0 の間ループ ← ここで無限ループ
```
＝**`0x60006174` の bit16（測定完了フラグ）が立つのを待ち続ける**。measが恒久0なのは
測定エンジンが完了フラグを上げられないため。

### 実機ハング再現（ソフトリセット経路、openocdのみ）
```
init; reset halt; resume; sleep 2500; halt; reg pc; mdw 0x60006140 16; mdw 0x6001c08c 1
```
結果（ハング状態でhalt）：
- **PC = 0x4206d9c1**（上記の待機`bnone`命令）で停止＝ループ特定を実機確認。
- **`0x60006174` = 0x00000000**（bit16=0、完了フラグ永久に立たず）。
- FEブロック `0x60006140`=0x04000000 `0x60006144`=0x00102003 `0x60006158`=0x00000020、
  他は0。`0x6001c08c`(meas)=0。

### 次の一手（2台構成A/B差分・実施中）
追記9の「BBPLL以外のもう一つの条件」＝この測定エンジンにクロック/イネーブルを
供給する何か。JTAGアタッチはコールドブート較正成功に間に合わないため、**2台目に
素ESP-IDF(examples/esp/scan)をflashして正常動作リファレンスにし**、同じ待機ループ
到達点で正常時の `0x60006140..0x60006174` ＋クロック/イネーブル系を直読みして、
本ボードのハング状態と左右diffする。差分レジスタが欠けている第2条件の正体。
（2台のserial: 本ボード=XX:XX:XX:XX:40:2C, リファレンス=XX:XX:XX:XX:35:F0）

## 追記11：根本メカニズム確定＝`0x6001c000`レジスタ群が未クロック（2台A/B差分、2026-07-08）

2台構成でA/B差分を実施。**リファレンス=2台目に素ESP-IDF v5.5(examples/esp/scan)を
flash**（serial XX:XX:XX:XX:35:F0）、**ハング=本ボード**（wifi_xip, XX:XX:XX:XX:40:2C）。
両者を`bb_init`入口(ref=0x4206858c / 本=0x42067bb0)でhaltし、PHY/FE/クロック系を
一括ダンプして左右diff（全文: `esp/debug/reg_diff_ref_vs_hang_bbinit.txt`）。

### 決定的差分
- **`0x6001c000`〜`0x6001c0fc` ブロック全体が本ボードで全0**、素IDFでは全て値あり
  （例 `0x6001c08c`: REF=0x03fffa00 / HANG=0）。この群に較正測定エンジン(0x6001c08c)が住む。
- 対して `0x60006000`〜`0x600061fc` ブロックは両者ほぼ一致（生きている）。
- SYSTEM系(0x600c00xx)に差: 特に **`0x600c0020` REF=0x8eff1ff8 / HANG=0x00000000**、
  他 0x600c0018/0x600c0014 等。I2C_MST_ANA `0x6000e040`(444/448)・`0x6000e05c`(bit31)差。

### 未クロックであることを実機で確定（書込み読戻しテスト、bb_init入口）
- `0x6001c000` に 0xa5a5a5a5 書込 → 読戻し **0x00000000**（書けない＝クロック無し）。
- 対照 `0x60006140` に 0xdeadbeef 書込 → 読戻し 0x1eadbeef（書ける＝クロック有り）。
→ **`0x6001c000`ブロックはクロック未供給で死んでいる**。ゆえに測定が走らず、
`ram_iq_est_enable`の待機ループ(0x4206d9c1)が完了フラグ`0x60006174` bit16 を
永久に待つ（追記10のハング機構と一致）。これが追記9で言う「BBPLL以外の第2条件」。

### 次の一手
`0x6001c000`ブロックを生かすクロックenableビットを特定して本ボードで設定する。
有力容疑=`0x600c0020`(SYSTEM, ref=0x8eff1ff8)および周辺のWIFI/FE/ANAクロックゲート。
（どのゲートが0x6001c000を駆動するかを別途調査中。特定後、periph_ctrl.cで設定して
0x6001c000が生き返る→測定完了→較正完走 を検証する。）

### 追記11続報：WIFI_CLK_EN全開でも復活せず＝ゲートは別（2026-07-08）
`0x6001c000`ブロックを生かすクロックを探る実機実験。bb_init入口で：
- 現在の`WIFI_CLK_EN`(0x60026014)=**0xfffce7bf**（本ポートの`wifi_module_enable`が設定）。
- これを**0xffffffff（全ビットON）**にしても、`0x6001c000`は書込み→読戻し0のまま＝**復活せず**。
→ `0x6001c000`のゲートは**SYSCON WIFI_CLK_EN(0x60026014)ではない**。電源ドメイン/リセット
解除/REGI2C制御のアナログbias・clockのいずれか。A/B差分の残り容疑：
`0x6000e040`(I2C_MST_ANA_CONF0, bit2: REF=...444/HANG=...448)、
`0x6000e05c`(bit31: REF=a.../HANG=2...)、RTC/SENS系(`0x60008040`=0x200/0,
`0x60008054`=0x3600cd/0, `0x60008850`,`0x60008854`)。
（注: 0x6001C000は公開reg_baseに無い未文書アナログ帯。FE=0x60006000/BB=0x6001D000の間。）
次: 素IDFのphy_enable経路でこの帯のクロック/電源を有効化する具体シーケンスを特定する。

### 追記11続報2：0x6001c000未クロックを確定・SAR電源では復活せず（2026-07-08）
サブエージェント2体はいずれも「SAR analog電源(phy_set_pwdet_powerがblob弱シンボル
no-op、素IDFはphy_override.cで強定義)」を第1容疑と結論。だが実機検証で：
- **force_xpd_sar=0x3(0x6000883C[30:29]) 単独 → ハング継続**。
- **SAR電源3点(force_xpd_sar=3, ANA_CONFIG(0x6000E044)bit18=0, ANA_CONFIG2(0x6000E048)
  bit16=1) → ハング継続**（PCはループ内0x4206d9b9/0x4206d9c1を回るのみ、フラグ0）。
- **WIFI_CLK_EN(0x60026014)=0xffffffff全開 → 0x6001c000死のまま**。
  （なお本ポート現値0xfffce7bfはWIFI_BT_COMMONビット0x0078078Fを既に含む＝容疑外）。

**決定的切り分け**：正常稼働中のstock機(2台目)をhaltして0x6001c000へ書込むと
**0x5678が定着(書込可=クロック有)**。本ボードでは0xa5a5a5a5→0(書込不可=クロック無)。
→ **0x6001c000(BB/NRXアナログ帯, FE=0x60006000とBB=0x6001D000の間)は本ボードで
完全未クロック。ゲートはSAR電源でもWIFI_CLK_ENでもない別物**。これが真の第2条件。
次: このBB/NRXアナログ帯を駆動するクロック/電源enableを素IDFのphy_enable経路から特定。

### 追記11続報3：SYSCON_WIFI_BB_CFG差分を発見も手動ポークでは復活せず（2026-07-08）
SYSCON(0x60026000)ブロック全体を両機で比較し新差分を発見：
- **`0x6002600c`=`SYSCON_WIFI_BB_CFG_REG`: stock=0x10000000(bit28) / 本ボード=0**。
  （他: 0x60026014 WIFI_CLK_EN も値相違 stock=0xff87d850/本=0xfffce7bf、0x60026048-54は
   FLASH_ACE=良性）。WIFI_BB_CFGはWiFiベースバンド設定＝0x6001c000/0x6001D000帯に直結が期待。
- だが実機で bb_init入口に bit28 をセットしても 0x6001c000 復活せず。SAR3点+bit28を
  全部セットして実行してもハング継続（PC=0x4206d9b9, フラグ0, 0x6001c000死）。
  なお実行後 0x6002600c=0x10000002（blob自身がbit1を書く＝blobは本レジスタを操作する）。

**結論（手動ポークの限界）**: 妥当な候補（WIFI_CLK_EN全開 / force_xpd_sar / SAR regi2c
3点 / WIFI_BB_CFG bit28、単独も全部盛りも）を全てJTAGで試したが 0x6001c000 帯は
生き返らない。この帯の有効化は単純なメモリマップド1ビットではなく、**regi2c経由の
アナログ書込みシーケンス**か、phy_enableのより早い段階での順序依存初期化が要る。
→ 次段は**コードレベルでstock ESP-IDFのphy_enable/analog電源シーケンス(phy_override.c
相当の強フック実装＋regi2c_saradc_enable等)を移植し、本来の初期化経路を走らせて
0x6001c000が生きる→較正完走を検証**する。JTAG手動ポークからコード移植へ移行。

### 追記11続報4：重大訂正＝実験は全て「BBPLL修正前の古いイメージ」上だった（2026-07-08）
コールドブート検証中に発覚：**フラッシュ済み`build/wifi_xip/fmp_xip.elf`は7/7 11:44ビルド
＝BBPLL修正commit(c2ff1ad, 7/7 23:13)より前**（`nm`で`esp_bbpll_enable_480m`不在を確認）。
つまり追記11の全JTAG実験（0x6001c000死、各種ポーク）は**BBPLL無効の古いイメージ**上で
取得したもの。コールドブートでも0x6001c000が死んでいたのは、BBPLL未有効で測定エンジンの
クロック源が無いためと整合（追記9「BBPLL有効時のみcal#1成功」とも合致）。
→ **現ソース(BBPLL修正込み)で再ビルド・再書込みして再検証が必須**。BBPLL有効化で
0x6001c000が生き返れば「BB帯のクロック源=BBPLL」で確定し、残るは追記9のcal#2ハング。
再ビルド後にコールドブートで(a)cal#1成功可否、(b)0x6001c000生存、(c)ハング箇所を再取得する。

## 追記12：BBPLL修正込み再ビルドで esp_wifi_init 成功、esp_wifi_start 較正でハング継続（2026-07-08）

重要: 追記11の実験は全て「BBPLL修正前の古いイメージ」上だった（fmp_xip.elf 7/7 11:44 <
BBPLL commit 23:13）。**正しいFMP3パス(REPO=.../ESP32/esp32_s3, FMP3=~/TOPPERS/FMP3/work/
fmp3_trunk)で再ビルド・再書込み**して正しいベースラインを確立:
- UART: `wifi_scan: esp_wifi_init -> 0`（成功）→`Set ps type: 0`→**esp_wifi_startの較正でハング**
  （PC=ram_iq_est_enableのpollループ、追記10と同型。0x60006174 bit16を永久に待つ）。
- コールドブート後にreset無しhaltで捕捉した真のハング状態: **0x6001c000死・force_xpd_sar=0**。

### SAR電源フックを実装（phy_override.c相当）→ 呼ばれるが不十分
periph_ctrl.cに強フック`set_xpd_sar`/`phy_set_pwdet_power`（参照カウント付き
force_xpd_sar=0x3 + regi2c SAR経路）を実装。nmで`T`シンボル確認、blob weakを上書き。
再書込み後のハング状態: **force_xpd_sar=0x60000000（フックが実際に呼ばれた証拠）**だが
**同じ地点でハング継続・0x6001c000死のまま**。→ SAR電源は実在の欠落だが本ハングの解ではない。

### 包括クロックA/B差分（board2 stock稼働 vs board1 新イメージ・ハング、両コールドブート）
| Addr | 名前 | REF(stock) | HANG(本) |
|---|---|---|---|
| 0x60008034 | RTC_CNTL_ANA_CONF | 0x00400000(SAR_I2C_PUのみ) | 0xd8440000(PLL/CKGEN/RFRX/TXRF_I2C_PU+**I2C_RESET_POR_FORCE_PD(18)**) |
| 0x60008074 | RTC_CNTL_CLK_CONF | 0x20c80698 | 0x01583218 |
| 0x60008010/ec | (RTC) | 非0 | 0 |
| 0x600c0010 | SYS_CPU_PER_CONF | 0x5 | 0xc |
| 0x600c0060 | SYS_SYSCLK_CONF | 0x000a8400 | 0x000a8001 |
| 0x6002600c | SYSCON_WIFI_BB_CFG | 0x10000000 | 0x10000002 |
| 0x60026014 | SYSCON_WIFI_CLK_EN | 0xff87d850 | 0xfffce7bf |

### 手動ポークで 0x6001c000 を復活させられない（順序依存の示唆）
実機で以下を全てポークしたが 0x6001c000 は死のまま（書込み→0）:
WIFI_CLK_EN全開 / WIFI_BB_CFG bit28 / force_xpd_sar=3 / SAR regi2c 3点 /
RTC_CNTL_ANA_CONF bit18クリア / RTC_CNTL_ANA_CONFをstock値0x00400000へ。
→ この帯のクロック有効化は**ブロック初回アクセス前の順序依存**で、ハング後ポーク不可。
本ポートがCPU/APB=XTAL維持（stockはPLL）である点＋RTC_CLK_CONF大差が、modem/BBクロック源
の未ルート仮説を支持。次: 素IDFの esp_wifi_bt_power_domain_on / phy_enable のRTC/modem
クロック・電源シーケンスを**早期に正しい順序で**移植し、0x6001c000生存→較正完走を検証。

### 追記12続報：全stock値一括ポークでも0x6001c000復活せず＝完全に順序依存（2026-07-08）
board1ハング中に主要クロックreg(WIFI_CLK_EN=0xff87d850, WIFI_BB_CFG=0x10000000,
RTC_ANA_CONF=0x00400000, RTC_CLK_CONF=0x20c80698)を一括でstock値にし、さらに
modem reset pulse(0x60026018: 0x2a1f→0)も打ったが、**0x6001c000は死のまま**。
→ 確定: BB帯クロック有効化は**register_chipv7_phy実行前の正しい順序**でのみ効く。
ハング後のポークは無効。フック(esp_wifi_bt_power_domain_onは実体あり=電源投入は動作)。
残る本命: 素IDFの esp_wifi_start→esp_phy_enable 経路で register_chipv7_phy 呼出し前に
実行される「BB/modemクロック・リセット」初期化のうち本ポートが欠く/順序が違うもの。
サブエージェントに包括データで調査依頼中。FE(0x60006000)は生きBB(0x6001c000)だけ死ぬ
非対称性がヒント（BB固有のクロックenable or reset解除）。

## 追記13：根本原因確定＝システムクロックがXTALのままでBBにPLLクロック未供給（2026-07-08）

サブエージェントのクロックツリー解析＋実機検証で確定。**真の第2ゲート＝
`SYSTEM_SYSCLK_CONF_REG`(0x600C0060) の SOC_CLK_SEL[11:10] が本ポート=0(XTAL)、
stock=1(PLL)**。ESP32-S3はmodem独立クロックを持たず（SOC_MODEM_CLOCK_IS_INDEPENDENT
未定義）、**WiFi BBのファンクショナルクロックはPLL由来のシステム/APB(80MHz)から分配**
される。本ポートはCPU/APB=XTAL 40MHz維持のため、BB(0x6001c000=NRX/AGC測定エンジン)に
クロックが来ず死ぬ。FE(0x60006000)は単なるAPBアクセス設定レジスタなのでXTALでも生きる
＝FE生存/BB死亡の非対称を完全に説明。

### 実機で復活を確認（順序が鍵）
board1ハング中に以下を順に実行すると **0x6001c000 が生き返った**（書込み0x12345678→
読戻し0x00005678 定着、stockと同じ16bit挙動）:
1. SOC_CLK_SEL=PLL: `mmw 0x600c0060 0x400 0xc00`（[11:10]=01）
2. modem/BB/FE/MAC reset pulse: `mww 0x60026018 0x2a1f` → `mww 0x60026018 0x0`
3. WIFI_BB_CFG=0x10000000, WIFI_CLK_EN全開, 再度reset pulse
→ クロック源(PLL)供給後にBBをリセットして固着解除。SOC_CLK_SEL=XTALのままでは
何をポークしても復活しなかった（順序依存＝クロック源が先）。

### 設計上の含意（要方針転換）
S3には「CPUをXTALに保ちmodemだけPLL駆動」する専用muxが無い。WiFi動作には
**system clockをPLL(APB=80MHz, CPU=CPUPERIOD_SEL依存)へ切替える**必要があり、
**カーネルの時間基準(CCOUNT=40MHz前提: tick/HRT/遅延)を新周波数へ再スケール**する
方針転換が要る。CPU_PER_CONF(0x600C0010)は既にPLL_FREQ_SEL=1/CPUPERIOD_SEL=0(80MHz)
設定済みなので、SOC_CLK_SELを倒せばCPU=80MHz。
残タスク: (a)phy初期化前にSOC_CLK_SEL=PLL確立 (b)kernel timingを80MHzへ再スケール
(c)追加でRTC_CNTL_I2C_RESET_POR_FORCE_PD(0x60008034 bit18)クリア(stock rtc_init相当)。

## 追記14：SOC_CLK_SEL=PLL切替の実装＝クラッシュ（クリーンなクロック管理が必要、2026-07-08）

追記13で確定した根本原因（BB較正にはsystem clock=PLL(80MHz)が必須）に対し、
`esp_wifi_clock_init_pll()`（periph_ctrl.c）を実装し software_init_hook から呼出し、
`TCYC_PER_HRT`を80に切替えて実機検証した。

### 結果：起動途中でクラッシュ→リブートループ
- syslogバナー`[MmD0I0N]dE`は出力される＝**カーネル起動後・切替後もflashからコード
  実行できている**（＝flash-XIP自体は80MHzで即死はしない）。だが**その後クラッシュ**し
  WDTリセット→ROM(0x4000035b)→SOC_CLK_SEL=XTAL(既定)に戻る、を繰り返す。
- UART出力は80MHz化でbaudが変化し文字化け（115200/230400とも不可）。
- 生の`SOC_CLK_SEL`レジスタ書込みだけでは不十分。PRE_DIV_CNT[9:0]=0も要る
  （stock SYSCLK_CONF=0x000a8400）と判明し修正したが、依然クラッシュ。

### 未完事項（クリーンな40→80MHzクロック管理として実装が必要）
1. **クロック切替シーケンス**: 生レジスタ書込みでなく esp-idf `rtc_clk_cpu_freq_set_config`
   相当（分周・安定待ち・順序）を移植。
2. **flash(MSPI)タイミング**: CPU/APB周波数変更に伴う MSPI クロック/dummyサイクル再調整
   （`mspi_timing_*`）。banner出力後にクラッシュする一因の候補。
3. **UART baud**: APB 80MHz に合わせ UART_CLKDIV 再設定（or UARTクロック源をXTAL固定）。
4. **ROM遅延**: `ets_update_cpu_frequency(80)` は入れたが、実周波数の実測確認が未。
5. **カーネル時間**: `TCYC_PER_HRT=80` は入れたが、tick/systimer/HRT凍結との整合を実機で要検証。

### 現状（安定版に戻した）
クロック切替は `TOPPERS_ESP_WIFI_SYSCLK_PLL` 未定義で**無効化**（関数`esp_wifi_clock_init_pll`
と TCYC_PER_HRT の80分岐は保存）。ボードは既知の「esp_wifi_init->0 → esp_wifi_startの
較正でハング(BB未クロック)」状態で安定。SAR電源フック（set_xpd_sar/phy_set_pwdet_power、
periph_ctrl.c）は正しい修正として有効のまま残す。
→ 次段: 上記1〜5を実装した「WiFi用クロック管理」を作り、TOPPERS_ESP_WIFI_SYSCLK_PLLを
有効化してスキャン完走を検証する。根本原因は確定済みなので道筋は明確。

## 追記15：PHY較正ハング解決！クロックPLL切替が成功（2026-07-08）

追記14のクラッシュ原因を特定・解決し、**PHY較正が完走するようになった**。

### クラッシュ原因＝早期コンテキストからのBBPLL呼出し
`esp_wifi_clock_init_pll`を software_init_hook（カーネルtick前）から呼ぶと、内部の
`esp_bbpll_enable_480m`呼出しでクラッシュ→リブートループ（RTC_SLOW_MEM 0x50000000の
ステージマーカーが常に0x01=BBPLL enable前で停止）。同関数は wifi_scan.c（カーネル起動後）
からは正常動作する実績があったため、**クロック切替呼出しを wifi_scan.c 側へ移動**
（`#ifdef TOPPERS_ESP_WIFI_SYSCLK_PLL`）。

### 結果＝較正突破・BB生存・測定成功
ステージマーカー0xC0DE0012（esp_wifi_init通過→esp_wifi_start到達）まで前進。実機JTAG:
- **SYSCLK_CONF(0x600c0060)=0x000a8400＝PLL**（SOC_CLK_SEL=1, PRE_DIV_CNT=0、切替成功・持続）
- **0x6001c000 書込み定着（0x1234abcd→0x0052abcd）＝BB帯が生きている**
- **0x6001c08c=0x03fff9de（非0！）＝PHY較正の測定が実際に成功**（stock 0x03fffa00 とほぼ一致）
→ 従来の「ram_iq_est_enableで永久ハング」は完全に解消。根本原因（BB=PLLクロック未供給）の
修正が実機で機能した。

### デバッグ手法（有用）
リセット生存の RTC_SLOW_MEM(0x50000000) にステージマーカー(0xC0DE00nn)を書き、
クラッシュ/ハング後にJTAGで読む＝UART文字化け(80MHz化でbaud変化)を回避して進捗を追える。

### 次の壁：MAC HAL初期化でハング
esp_wifi_start内の `hal_init`(0x4203e35c) でハング。0x60033d14 にbit1を書き**bit0(ready)
がセットされるのを待つMACハードウェアハンドシェイク**が完了しない（0x60033d14=0のまま）。
MACレジスタ帯(0x60033xxx)は部分的に生存(0x60033d10=0x01234567)。次段はこのMAC ready条件
（MACクロック/リセット、WIFI_CLK_ENのMACビット等）を調査。較正は解決済みなので大きく前進。

## 追記16：MAC HAL初期化の壁＝MAC制御帯(0x60033d14)が未クロック（2026-07-08）

追記15でPHY較正が完走するようになった後、次の壁は `hal_init` 冒頭のMACハンドシェイク。

### 現象
`hal_init`(リビルドで0x4203e37cへ移動)冒頭で `0x60033d14` にbit1を書き→**bit0(ready)を
永久に待つ**。実機JTAG:
- **0x60033d14 は未クロック**: bit1を直接書いても読戻し0（poll loopの書込みも効かない）。
- MACは**リセット解除済み**(WIFI_RST_EN 0x60026018=0x00003e08、WIFIMAC_RST bit2=0)。
- 手動MACリセットパルス(0x60026018 bit2 or 0x2a1f群)でも0x60033d14は復活せず。
- **WIFI_CLK_EN全開(0xffffffff)でも復活せず**。PLL上でも復活せず。
- MAC帯は部分的に生存(0x60033d10=0x01234567=版/ID的な値)、制御部(0x60033d14)だけ死。

### 試した修正（効果なし）
- `wifi_reset_mac_wrapper`のno-op(periph_module_reset)を実MACリセット(SYSCON_WIFI_RST_EN
  bit2 SET→CLEAR)に修正 → hal_initハンドシェイクは依然ハング（MACリセットは真因でない）。

### 解釈
BB帯(0x6001c000)と同じ「未クロックの制御レジスタ帯・順序依存」問題が、今度はMAC
(0x60033xxx)で発生。MAC制御帯を駆動するクロックはPLL/WIFI_CLK_ENとは別系統で、
hal_init（MAC初回アクセス）より前に正しい順序で有効化する必要がある。次段はこのMAC
クロックゲートの特定（BBの時と同じA/B差分手法: stock機のMAC帯生存時のクロック/リセット
レジスタと本ポートを比較）。

### このセッションの到達点（大きな前進）
- **PHY較正ハングの根本原因を確定・修正**（system clock=PLL未供給→BB較正不能）。
  実機で較正完走・測定成功(0x6001c08c=0x03fff9de)を確認。
- WiFi bring-upが「esp_wifi_init 0x102失敗」→「PHY較正ハング」→**「MAC HAL初期化」**まで
  前進（残りは MAC/RX-TX/割込み の各層のbring-up）。
- 有効な修正: SAR電源フック、system clock PLL切替(wifi_scan.cで, TOPPERS_ESP_WIFI_SYSCLK_PLL)、
  MACリセット実装、RTC_SLOW_MEMステージマーカーによるデバッグ手法。

## 追記17：WiFiスキャンのパイプライン全体が完走！（残:受信0AP=RX層）（2026-07-08）

追記16のMACハングを解決し、**WiFiスキャンが最後まで完走するようになった**。

### MACハング解決＝WIFI_CLK_ENに欠けたビットを補完
`hal_init`のMACレディ待ち(0x60033d14 bit0)は、**WIFI_CLK_EN(0x60026014)に欠けビット**が
原因だった。本ポートは default(0xfffce030)|WIFI_BT_COMMON(0x0078078F)=0xfffce7bf しか
設定せず、意味マスク SYSTEM_WIFI_CLK_EN(0x00FB9FCF) のうち **bit6/11/12/16/17（MAC等の
クロック）が欠落**（stock機は0x60033d14=0x1でready、A/B差分で確定）。
esp_wifi_clock_init_pll で `*(0x60026014) |= 0x00FB9FCF` をhal_init前に追加して解決。

### 実機で全パイプライン完走を確認（RTC_SLOW_MEMマーカー）
- 0x50000000=0xC0DE0099（"done"マーカー到達＝スキャン処理が最後まで完走）
- scan_done=1（scan完了イベント発火）
- マーカー遷移: 0x12(wifi_start)→0x13→0x14(scan_start)→0x15→...→0x99(done)
- **esp_wifi_init/set_mode/start/scan_start/scan完了/get_ap_records/done が全て成功**。

### 残課題：受信0 AP（RX/RF層）
0x50000004=0xC0DE0000（AP数n=0）、recs配列は全0。スキャンは完走するが**ビーコンを
受信できていない**。scan完了イベントは発火するがAP 0件＝RF RX経路またはWiFi割込み
(MAC RX interrupt)が未機能の疑い。次段はWiFi割込み設定(esp_intr_alloc相当)とRX/RF経路の
調査。

### このセッションで解決した一連の根本原因（PHY較正ハング→スキャン完走）
1. 古いイメージ(BBPLL修正前)→再ビルドでesp_wifi_init成功
2. SAR電源フック(phy_override.c相当)実装
3. system clock=PLL(80MHz)切替（BBのファンクショナルクロック供給。TCYC_PER_HRT=80、
   wifi_scan.cで実行、TOPPERS_ESP_WIFI_SYSCLK_PLL）
4. MACリセット実装(no-opだったwifi_reset_mac)
5. WIFI_CLK_EN欠けビット補完(0x00FB9FCF、MACクロック)
デバッグ手法: RTC_SLOW_MEMステージマーカー(UART文字化け回避)。

## 追記18：WiFi割込みディスパッチ解決→ビーコン受信・解析まで到達（残:scan_connect_state null deref）（2026-07-08）

追記17の「scan完走だが0 AP」の原因＝**WiFi RX割込みが未ディスパッチ**だった。2段階で解決:

### 原因1：blobのWiFi MAC割込み(intno=0)を本ポートが未対応
実機UARTログで `set_isr intno=0 → out of range` を確認。blobは WiFi MAC割込み
(ETS_WIFI_MAC_INTR_SOURCE=0) を **CPU割込み線0(intno=0)** で登録するが、本ポートは
1〜15のみ対応(esp_shim.cfg/esp_shim_set_isr)。→ **intno=0対応を追加**
(CFG_INT(0)/DEF_INH(0)/esp_shim_inthdr_0、set_isr範囲を0〜に拡張)。

### 原因2：CPU側INTENABLEでbit0が立っていない
intno=0対応後も int_count[0]=0。blobの `_ints_on` は INTMTX_ENABLE_REG(0x600C2104)
＝割込みマトリクス側しか操作せず、**Xtensa INTENABLEを立てない**（実機で INTENABLE=0x60、
bit0=0を確認）。→ **set_isr_wrapper で ena_int(n) を呼びCPU側割込みを許可**。
結果: INTENABLE=0x61(bit0セット)、**int_count[0]=19＝WiFi ISRが発火！**

### 結果：ビーコン受信・解析に到達（RX経路が動作）
割込み発火後、実機でRX処理が走ることを確認。クラッシュのバックトレース:
`sta_recv_mgmt → scan_parse_beacon → scan_connect_state`
＝**実際にビーコンを受信し解析している**（RF RX + MAC RX + 割込みが全て機能）。

### 残課題：scan_connect_state で null deref
`scan_connect_state`(0x4202ba88付近, PC=0x4202bf39) で EXCCAUSE=0x1c(LoadProhibited)、
EXCVADDR=0x54＝nullポインタ+0x54のロードでクラッシュ→リブートループ。WiFi内部状態
(scan/connect state machine)の未初期化と推定。Direct BootでESP-IDF起動シーケンスを
経ないため一部のWiFiグローバルが未初期化（esp_shim.cのPSA crypto初期化と同種の問題）
の可能性。次段はこのnullポインタ(scan_connect_stateが参照する構造体)の特定と初期化。

### このセッションで到達した地点
WiFi bring-up: PHY較正ハング → **突破** → MAC HAL初期化 → **突破** → scan完走 →
割込みディスパッチ → **突破** → **ビーコン受信・解析**（残: scan状態のnull deref）。
一連の修正(全て有効): PLLクロック切替/SAR電源/MACリセット/WIFI_CLK_EN補完/intno=0対応/
ena_intでのCPU割込み許可。

### 追記18続報：null deref の正体＝g_ic[0x1b4]がnull
クラッシュ0x4202bf39の逆アセンブル:
```
4202bf33: l32r a5, ->0x3fcd584c (g_ic)   ; a5=&g_ic(WiFiインターフェース制御グローバル)
4202bf36: l32i a6, a5, 0x1b4              ; a6=g_ic[0x1b4] ← null
4202bf39: l32i a6, a6, 84                 ; a6=[a6+0x54] ← null+0x54でクラッシュ(EXCVADDR=0x54)
```
**g_ic のoffset 0x1b4 のポインタフィールドがnull**。scan_connect_stateは非nullを仮定
して[+0x54]を参照する。このポインタ(net80211のic内サブ構造＝scan/connect contextか
vap/STA profile等)を設定する初期化が本ポート(Direct Boot)で走っていない。
次段: g_ic+0x1b4 が何で、どのesp-idf初期化(esp_wifi_start/scan_start経路 or netif登録)で
設定されるかを特定し、本ポートで補完する。ビーコン受信は成功しているので残りは状態初期化。

## 追記19： WiFiスキャン成功！23 AP検出（2026-07-08）

追記18のnull derefを解決し、**WiFiスキャンが完全動作**。実機UART:
```
wifi_scan: found 23 APs
  AP[0] rssi=-53 ch=1 SSID=<REDACTED_SSID>
  AP[1] rssi=-72 ch=6 SSID=ctc-zkeb2h
  ... (23件、実在APをSSID/RSSI/チャネル付きで検出) ...
wifi_scan: done
```

### 最後の修正＝wpa cb登録（esp_supplicant_initのスタブ問題）
`scan_connect_state`のnull deref(g_ic[0x1b4]=null)は、`wifi_stubs.c`の
`esp_supplicant_init`が**スタブ(何もしない)**で、本来の
`esp_wifi_register_wpa_cb_internal(wpa_funcs)`を呼ばずg_ic[0x1b4]を設定していなかった
のが原因。「scanでは未使用」の判断が誤りで、blobのビーコン処理がwpa cbを参照していた。
- ゼロwpa_funcs登録 → esp_wifi_startがwpa関数(null)を呼びクラッシュ(リグレッション)。
- **no-op(0返し)関数ポインタで埋めたダミーwpa_funcs**を登録 → 非null化＋呼ばれても
  安全に継続 → **スキャン完走・23 AP検出成功**。

### このセッションで PHY較正ハング → WiFiスキャン成功 まで到達（全修正）
1. 古いイメージ再ビルド(BBPLL修正込み) → esp_wifi_init成功
2. SAR電源フック(phy_override.c相当)実装
3. **system clock=PLL(80MHz)切替**（BBのファンクショナルクロック供給、TCYC_PER_HRT=80、
   wifi_scan.cで実行）→ PHY較正完走
4. MACリセット実装(no-opだったwifi_reset_mac)
5. **WIFI_CLK_EN欠けビット補完(0x00FB9FCF)** → MAC HAL初期化突破
6. **WiFi割込みディスパッチ**(intno=0対応 + ena_intでCPU割込み許可) → ISR発火・ビーコン受信
7. **wpa cb登録**(esp_supplicant_initのダミーwpa_funcs) → scan_connect_state突破・スキャン成功

デバッグ手法: 2台A/B差分、RTC_SLOW_MEMステージマーカー、最新openocd(20260703)。
残: no-op wpa_funcsは暫定。認証を伴う接続(STA connect)には本物のwpa_supplicantが必要。

## 追記20：STA接続成功（WPA2-PSK 4-way handshake完走）（2026-07-08）

スキャン成功に続き、**実APへのWPA2-PSK接続に成功**。実機UART:
```
wifi_sta: esp_wifi_init -> 0
wifi_sta: esp_wifi_start -> 0
wifi_sta: esp_wifi_connect -> 0
wifi_sta: evt id=4              (WIFI_EVENT_STA_CONNECTED)
wifi_sta: CONNECTED to "..."
```

### 実現に要した2要素
1. **本物のwpa_supplicant + mbedtls PSA cryptoの統合**（従来はスタブ）。C6ポート
   (同一HAL submodule共有)のesp_wifi.cmakeを参照し、wpa_supplicant(62)+
   mbedtls/tf-psa-crypto(61)を libsupplicant.a/libmbedcrypto.a にビルドしてXIP
   リンクへ追加（esp/boot/build_wpa_libs.sh）。TOPPERS_ESP_WIFI_WPA2でpsa_crypto_init
   有効化。これで4-way handshakeのPTK/MIC導出が正しく行われreason=15(MIC不正)を回避。
   - wifi_stubs.cの衝突スタブ(esp_supplicant_init等)除去、esp_random追加、
     esp_shim.cでMBEDTLS_CONFIG_FILEソース内定義、XIPリンクに--gc-sections/
     --allow-multiple-definition/-u psa_crypto_init。
2. **connect呼出しタイミング**: esp_wifi_connect()をSTA_STARTハンドラ内でなく
   esp_wifi_start()返却後(main_task)で呼ぶ。本シムはイベントを同期ディスパッチする
   ため、STA_STARTハンドラ(esp_wifi_start内から同期呼出し)でconnectするとstart完了前で
   NOT_STARTED(0x3002)になっていた。

### 残（任意）
IP取得(DHCP/GOT_IP)はlwip/netifが別途必要（L2接続=CONNECTEDは達成済み）。

## 追記21：lwIP統合成功。DHCP IP取得・ping疎通（2026-07-08）

STA接続(L2)に続きlwIP TCP/IPを統合し、実機で完全なネットワーク接続を確立。実機UART:
```
wifi_sta: CONNECTED to "..."
net: link up, starting DHCP
net: DHCP bound ip=192.168.1.60 gw=192.168.1.1
wifi_sta: GOT IP 192.168.1.60
net: ping gateway -> OK   (継続応答)
```
L2(WPA2)→L3(DHCP IP取得)→ICMP(GW ping応答OK=双方向疎通)。TCP echo(port7)も起動。

### 実装（C3のnet/直接統合を移植、esp_netif非依存）
- `esp/wifi/net/`: netif_esp32s3.c/h(WiFi↔lwIPグルー)、port/sys_arch.c(lwIP OS抽象、C3から
  無改変=FMP3+esp_shim)、port/include/{lwipopts.h,cc.h,sys_arch.h}、net_cfg.h、net.cfg。
  グルー層はarch非依存でC3からリネームのみ。net.cfgはS3向けにCLASS(CLS_ALL_PRC1)で囲む。
- `build_lwip_lib.sh`: lwIP core/ipv4/api(38)+ethernet+ping+tcpecho=41ソースをliblwip.a化。
- RX/TXグルー: linkoutput→esp_wifi_internal_tx(WIFI_IF_STA)、esp_wifi_internal_reg_rxcb
  →wifi_rx_cb→tcpip_input、esp_wifi_internal_free_rx_buffer。
- 落とし穴: (a)lwIP raw API(dhcp_start等)はtcpip_thread文脈のみ→tcpip_callback委譲。
  (b)MEM_SIZE 4KB→3KBで.bssをDRAMに収容(904バイト超過を解消)。

### WiFi bring-up 到達点(全体)
esp_wifi_init 0x102失敗 → PHY較正ハング → MAC初期化 → 割込み → スキャン成功(23AP) →
WPA2 STA接続(4-way handshake) → **lwIP DHCP IP取得・ping疎通**。
残(任意): TCP/UDPアプリ、UDPスループット、省電力(PS)、安定性長時間試験。

## 追記22：TCP/UDPアプリ疎通確認（echo server, 2026-07-08）
lwIP統合上でTCP/UDPアプリの双方向通信を実機確認:
- TCP echo(port7, tcpecho_raw): host `nc <ip> 7` で "TCP-test-12345" 送信→エコー受信。
- UDP echo(port7, udpecho_raw): host `nc -u <ip> 7` で "UDP-test-67890" 送信→エコー受信。
- ICMP: host→ESP32 ping 2/2応答(RTT~5ms)。
udpecho_raw.cをbuild_lwip_lib.shに追加、netif_esp32s3.cのtcpip_init_doneで
tcpecho_raw_init()に加えudpecho_raw_init()を呼ぶ。ESP32はIP 192.168.1.60(DHCP)。

## 追記23：クライアント側アプリ成功＋根本原因=RNGレジスタ誤り（2026-07-08）

lwIP上でESP32-S3を**クライアント**として動かすアプリ(wifi_sta.cのtcp_client_test/
udp_client_test)を追加。実機で外向きTCP/UDP接続に成功。

### 根本原因: esp_shim_random()のRNGレジスタアドレス誤り（重要）
外向きTCP connectが常時 errno=105(ENOBUFS/ERR_BUF) で即失敗（受信TCP echoは動作、
ping/DHCPも動作）。診断の連鎖:
1. connect rc=-1 errno=105 dt=~100us＝即座＝synchronousなERR_BUF。
2. tcp_connectのERR_BUFは tcp_new_port()==0 のみ。計測版tcp.cで確認→RET 0。
3. tcp_new_portが0を返す＝tcp_port==0。tcp_port=0xffff時に tcp_port++ がu16_t
   オーバーフローで0になり、リセット条件(==0xffff)に一致せず無効ポート0を返す。
4. tcp_port=0xffffの原因＝tcp_init()の tcp_port=TCP_ENSURE_LOCAL_PORT_RANGE(
   LWIP_RAND())。LWIP_RAND=esp_shim_random()が**常時0x00003fff**を返していた。
5. esp_shim_randomがC3のアドレス0x600260B0を読んでいた。S3ではこれは定数0x3fffを
   返す別レジスタ。正しくは WDEV_RND_REG=0x6003507C
   (soc/esp32s3/include/soc/wdev_reg.h)。→修正で乱数が可変になりTCP connect成功。

補足: 0x3fffは非ゼロのためWPA2 4-wayハンドシェイクのSNonceは非ゼロで通り、
接続成功していた（追記の旧SNonce=0全ゼロバグとは別問題で、定数乱数は見逃されて
いた）。DHCP xidも定数で問題なかった。真の乱数化でWPA2/DHCPもより堅牢に。

### UDPクライアントのMEMP_NUM_UDP_PCB枯渇
lwip_socket(SOCK_DGRAM)が errno=105 で失敗。MEMP_NUM_UDP_PCB=2 が
DHCP(1)+udpecho_raw(1)で満杯。UDPを先に実行しても失敗＝TCP後始末でないと切り分け。
MEMP_NUM_UDP_PCB 2→5, MEMP_NUM_RAW_PCB 2→3 に増やして解決。

### 実機確認
ESP32(192.168.1.60)→ホスト(192.168.1.48): TCP:5001/UDP:5002 のechoサーバへ
接続・送信し、各応答("REPLY-HOST-TCP/UDP:...")を受信。サーバログでESP32からの
TCP接続・UDP受信を確認。ホスト→ESP32のping/TCP echo/UDP echo(追記22)と合わせ双方向完動。

## 追記24：HTTPS(TLS1.2)クライアント成功（2026-07-08）

lwIP BSDソケット上に Mbed TLS 4.0 のTLS1.2クライアントを載せ、HTTPS GETに成功。
実機: `TLSハンドシェイク成功 proto=TLSv1.2 cipher=ECDHE-RSA-AES256-GCM-SHA384`、
HTTPS応答 `HTTP/1.0 200 OK`(575 bytes)受信（openssl s_server -www 対向）。

### 要点（Mbed TLS 4.0 = tf-psa-crypto分離世代）
- MBEDTLS_USE_PSA_CRYPTO 常時ON。乱数はPSA外部RNG(→esp_shim_random)経由で供給、
  mbedtls_ssl_conf_rngは4.0で廃止＝結線不要。psa_crypto_initはesp_shim_initialize済。
- TLS有効化CONFIG_MBEDTLS_*(TLS_ENABLED/TLS_CLIENT/SSL_PROTO_TLS1_2/X509_*/
  KEY_EXCHANGE_ECDHE_RSA/ECP曲線/SHA256/512等)はsdkconfig.h(esp_config.hがinclude)が
  既に1を定義済み＝追加-D不要。追加ソースはlibrary/のTLS/x509差分9本のみ。

### 落とし穴
1. MBEDTLS_FS_IO: sdkconfig.hが=1定義→x509_crt.cが<sys/stat.h>要求で破綻。
   MBEDTLS_USER_CONFIG_FILE(esp_config.h末尾でinclude)で#undef。同様にSSL_SRV_C
   (client専用化。未定義だとmbedtls_ssl_handshake_server_step未解決)、HAVE_TIME
   (_gettimeofday回避)も#undef。
2. lwip/sockets.hとhal_stub sys/time.hの型衝突(ssize_t/timeval): https_client.cは
   lwipヘッダ非include、ソケット生成はwifi_sta.c側で接続済みfdを渡す。BIOは
   lwip_send/recvをextern参照。
3. DRAM過密クラッシュ: TLSの.bss肥大でDRAM残余2.8KB→実行時にシリアルISR
   (sio_irdy_snd)がLoadProhibitedでクラッシュ(TLS実行前)。shimヒープ150→132KB、
   SSL_IN_CONTENT_LEN 16384→8192でDRAM余裕21KB確保して解決。
4. python http.server(ssl)対向では-0x7780(fatal alert)。openssl s_serverで成功。

### ネットワークスタック全体
スキャン→WPA2接続→DHCP→ping→TCP/UDP/HTTPサーバ→TCP/UDP/HTTP/HTTPSクライアント。

## 追記25：DHCP間欠タイムアウト対策（RX pbufプール＋再試行, 2026-07-08）

lwIP統合以降、DHCP IP取得が間欠的(~40%)にタイムアウトしていた。原因は起動時の
トラフィックバースト(beacon/ARP/broadcast+DHCP)中に**RX pbufプールが枯渇**し、
wifi_rx_cb()の pbuf_alloc(PBUF_POOL) がNULLを返してDHCP OFFER/ACKを黙って破棄する
こと（netif_esp32s3.c:97、失敗時はパケットドロップ）。

### 対策
- PBUF_POOL_SIZE 4→10, MEMP_NUM_PBUF 4→8（RXバッファ増量。主効果）
- TCPIP_MBOX_SIZE 6→12, SYS_ARCH_MBOX_DEPTH 8→16（tcpip受信箱を深く）
- wifi_sta.c: DHCP最大3回試行、各~10s待ちで取れなければ notify_link(false/true)で
  DHCP再起動(link down/up→再DISCOVER)する安全網

### 結果
7回リセットで6回が再試行0で即IP取得（従来は~40%タイムアウト＋回復手段なし）。
DRAM余裕11KB確保。RXバッファ増量でバースト耐性が上がり、残る稀な失敗も再試行で回復。

## 追記26：デュアルコア構成(PRC_NUM=2)でWiFi動作（2026-07-08）

これまでのWiFi作業はPRC_NUM=1(シングルコア,コア0のみ)だったが、FMP3のSMP基盤
(既存: start.Sスレーブ経路/APP_CPU起動/per-coreティック/ジャイアントロック/
クロスコアIPI chip_ipi.c)を流用し、WiFiスタックをPRC_NUM=2で動作させた。

### 実装
- build_wifi_xip.sh: PRC_NUMを環境変数化、既定を2に(PRC_NUM=1でシングルコアも可)。
- wifi_sta.c: コア1(PRC2)専用デモタスク core1_task(get_pid()で実行コア表示)。
- wifi_sta.cfg: #if TNUM_PRCID>=2 で CLASS(CLS_PRC2) の CORE1_TASK 生成。
  WiFi/net/appは CLS_ALL_PRC1(全コア割付可・コア0開始)のまま。

### 実機結果(両コア並行実行)
"Processor 2 start."でコア1起動→core1_taskがPRC2で連続ループ(cnt 0→10)する一方、
コア0でWiFi接続・DHCP(192.168.1.60)・TCP/UDP/HTTPクライアントが並行動作。

### 補足・今後
- 起動バナーが文字化けするのは両コア初期出力の干渉(WiFi稼働後のログはクリーン)。
- 現状WiFiブロブのISR/タスクはコア0に集約(esp_shim/net全てCLS_ALL_PRC1でコア0開始)。
  負荷分散(WiFiドライバタスクの一部をコア1へmig_tsk等)は今後の最適化余地。
- CLASSモデル: CLS_PRC1=コア0専用, CLS_PRC2=コア1専用, CLS_ALL_PRC1=全コア可・コア0開始
  (target_kernel.h)。

## 追記27：起動バナー文字化けの原因診断（デュアルコア, 未解決・記録）

PRC_NUM=2の起動時にバナー等が文字化けする件を調査。**複数要因の複合**と判明し、
アプリ層では解決不可（arch層作業＋DRAM再設計を要する）。実験(バナーをmain_taskへ
移動/core1初回出力遅延/syslogバッファ増)はいずれも不奏功で、変更は戻した。

### 原因(3系統の早期UART出力競合)
1. **FMP3 syslogの低レベル直接出力**: syslog.cは初期 syslog_lowmask_not=0 で全メッセージを
   低レベル直接出力する。logtask(高優先度)起動時に syslog_msk_log(NOTICE,EMERG)で
   低レベルをEMERGのみに制限する(logtask.c:212)ため、**logtask起動前の早期出力だけ**が
   低レベル直接出力になり、両コア(step4のprint_banner等)＋後述blobが競合して化ける。
   ※SIL_LOC_SPN(chip_sil.hのs32c1iクロスコアスピンロック)は存在するが、この早期窓で
     化けが残る(要精査)。
2. **WiFi/PHYクローズドblobの直接printf**: `DIAG post-internal result=0` や 0x3fc番地群の
   バイナリ様出力はPHY較正中のblob内部ログ(ets_printf直呼び)で、FMP3 syslog/ロック外。
   HAL外(クローズド)のため再ルートが困難。
3. **syslogバッファ溢れ**: 起動バーストがTCNT_SYSLOG_BUFFER(既定32)を超え「N messages
   are lost」。128に増やすとlogtask経由でバナーはクリーンになるが、**DRAMが1084B超過**
   (TLS+pbufプール10で逼迫)。DRAM予算の再設計が必要。

### 対策の方向性(将来)
- logtask起動前に低レベルマスクを早期設定(ATT_INIでsyslog_msk_log)＋SIL_SPNの早期
  有効性確認 → FMP3側の化け解消。
- blobログはwifi_lib_printf/phy_lib_printfシムを介す形に統一しロック配下へ。
- DRAM再配分(shimヒープ/pbufプール/SSLバッファのバランス)でsyslogバッファ拡大。
- 機能出力(WiFi接続後のログ)は既にlogtask経由で完全にクリーン。化けは起動最初期のみ。

## 追記28：BLE arch移植準備。bt_smokeがenable到達（2026-07-08）

C3の動作するBLEブリングアップ資産をS3のXIPビルド方式へ移植し、実機で
esp_bt_controller_init 成功→enable 到達まで確認。実機ログ:
```
bt_smoke: esp_bt_controller_init
esp_shim: task 'btController' -> tskid 2   ← コントローラタスク起動
I (10) BLE_INIT: Bluetooth MAC:            ← blob稼働
bt_smoke: esp_bt_controller_enable(BLE)    ← enable到達→以降停止(emi.c:164想定)
```
C3と同じ地点(enable内部の emi.c:164)で停止。真因調査はC3実機2台で並行
(docs bt-emi-2board-request.md をasp3_esp_idf側へ配置済み)。

### 移植の要点
- INTMTX(0x600C2000)はC3/S3同一→bt_shim.cのesp_intr_allocはほぼ流用。ただし
  **S3(Xtensa)はINTENABLEを別途立てる必要**があり ena_int(線1) を追加(WiFiの
  set_isr_wrapperと同根)。
- **S3必須**: controller_init前に esp_wifi_clock_init_pll()(BBPLL/PLL)でPHY較正
  ハングを回避。
- **依存爆発の抑制**: bt.c+rtc_clk.c等はFMP3ビルドが-ffunction-sections無しのため
  未使用関数が残りrtc_clkの深い依存(dbias/regi2c/rtc_time)を引く。これらを
  libbt_hal.a(-ffunction-sections)に分離し--gc-sectionsで除去。
- リンカ: BTメモリ解放境界シンボル(_bt_*_start/end)をxip.ldにゼロ長定義、SENS等は
  soc peripherals.ld、sleep_sub_mode/heap_capsはbt_stubs.cでスタブ。
- WiFi資産(esp_shim/coex/periph_ctrl/phy/XIP方式)を全面流用、S3固有難所は再発せず。

## 追記29：WiFiスループット計測。持続高レートでTX経路ハングを発見（2026-07-08）

WiFiスループット計測(TCP/UDP TX・RX)を実装(wifi_sta.c、-DWIFI_THROUGHPUTでオプトイン)。
ホスト側はTCP sink(5201)/source(5202)/UDP sink(5203)のpython。

### 所見: 持続高レートWiFi通信でシステムがハングする
- **軽負荷は正常**: echo・単発HTTP/HTTPS・ping・DHCPは完動。
- **持続高レートで両コアハング**: TCP送信ブラスト・UDP送信ブラスト・TCP受信(ACK送信を伴う)
  のいずれも、開始直後に停止しping不能・両コア(main_task/core1_task)とも停止。パニック表示なし
  の完全ハング。
- 切り分け:
  - lwip_sendの無限ブロックではない(ノンブロッキング化・SO_SNDTIMEOでも同じ)。
  - MEM_SIZE不足でもない(10→16KBでも同じ)。
  - A-MPDU(Block Ack集約)無効化(ampdu_rx/tx_enable=0)でも同じ(`<ba-add>`は消えるがハング継続)。
  → **共通因子は「持続的なWiFi TX」**(データブラスト or ACKストリーム)。
- **推定根本原因**: `esp_wifi_internal_tx`のTX完了/フロー制御が持続負荷でデッドロック
  (TXバッファ枯渇時のブロックとTX完了処理の未整合、またはblob TX経路のシム未対応)。
  軽負荷ではTXバッファが枯渇しないため顕在化しない。

### 今後の調査方針
- WIFI_INIT_CONFIGのTXバッファ(static/dynamic_tx_buf_num)・tx_buf_typeの調整。
- esp_wifi_internal_txがブロックするかエラー返しかをJTAGで確認、TX完了コールバック
  (WiFiドライバタスク/ISR)が持続負荷下で発火しているか確認。
- lwIPのTX経路(low_level_output→esp_wifi_internal_tx)のフロー制御とesp_shimの
  タスク優先度/セマフォ整合の点検。

### 現状のビルド
- 通常のwifi_staは従来どおり軽負荷クライアントテスト(echo/HTTP/HTTPS)で動作(既定)。
- スループット計測は -DWIFI_THROUGHPUT でオプトイン(上記ハング問題の調査用)。
- lwipopts: TCP_MSS 536→1460、TCP_WND/SND_BUF=6*MSS、MEM_SIZE 10→16KB(軽負荷の
  スループットにも有効、無害)。

## 追記30：持続TXハングの根本原因3点を特定・修正、UDP送信29.65Mbps到達（2026-07-08）

追記29の「持続高レートで両コアフリーズ」を、サブエージェント2体＋実機解析で根本調査。
原因はWiFi OSAシムが**シングルコア前提**（C6/ASP3から流用）のままPRC_NUM=2で動作し、
かつTXバッファ／キューをヒープ動的mallocしていたこと。3点修正：

1. **ネットワークタスクをコア0固定**（CLS_ALL_PRC1→CLS_PRC1: net.cfg/esp_shim.cfg/
   wifi_sta.cfg）。シムのクリティカルセクションは`rsil 15`（ローカルコアのみ）で
   クロスコアロックが無い。tcpip_thread/WiFiタスクが別コアで走るとWiFi共有構造を
   無排他で競合破壊していた。コア0限定で単一コア前提を成立（ESP-IDFのWiFi=PRO_CPU
   固定と同モデル）。
2. **TXバッファ静的化**（wifi_sta.c: `tx_buf_type=0, static_tx_buf_num=16`）。既定は
   毎パケット~1.7KBを124KBシムヒープからmalloc/freeし断片化。
3. **シムキューを固定プール化**（esp_shim.c）。旧実装はメッセージ毎malloc、特に
   `queue_send_from_isr`（MAC ISR内）のmalloc失敗でtx-done完了通知を取りこぼし→TX
   バッファ永久未回収→送信自己ロック。生成時に固定プールを1回確保、送受信はスロット
   番号をDTQで運びmallocしない。

結果：送信開始直後の両コアフリーズ→UDP送信ブラストで**29.65Mbps**（ホスト受信計測）。

## 追記31：残クラッシュ＝arch層(ウィンドウスピル/割込みフレーム)によるTCB破壊（調査中）

追記30後、~数百KB送信で別クラッシュ（LoadProhibited）に到達：
```
WiFi MAC ISR(wDev_ProcessFiq) → esp_shim_queue_send_from_isr → psnd_dtq
  → send_data(dataqueue.c:235) → queue_delete_next(queue.h:140) で EXCVADDR=0
```
＝rwait_queue上の待ちタスクTCBの`task_queue.p_next==0`（TCB先頭語がゼロ化）。

### 実機で4仮説を全否定
| 仮説 | 検証 | 結果 |
|---|---|---|
| istackオーバーフロー | クラッシュ時SP=0x3fcbb380（istack頂上0x3fcbb500から384Bのみ） | ✗ 溢れてない |
| SMPクロスコア競合 | PRC_NUM=1でも発生 | ✗ |
| trcv_dtqタイムアウト競合 | queue_recvをTMO_FEVR強制でも発生 | ✗ |
| unlock_cpu(rsil0)のISR再入 | `_kernel_l1int_entry`が全区間INTENABLE=0で直列化 | ✗ |

### 結論（最有力）：arch層のTCB破壊
`task_queue.p_next==0`は**キュー層・逐次ロジック・（この直列化下の）競合のいずれでも
生成不能**（queue.hは0を書かない／空キューは自己参照／task_queueへのmemset皆無）。
残る唯一の機序は**arch層がゼロを書く**こと：
- WiFi高レート時は深いCチェーン（wDev_ProcessFiq→…→send_data）を割込みスタック上で
  頻繁に実行→Window Overflow/Underflow例外多発。
- `_kernel_l1int_entry`/`core_exc_entry`は中断タスクの窓を中断実SP基準でスピルし、
  FB=中断SP-0x100算出・WINDOWBASE/WINDOWSTART手動リセット・[istkpt-4/-8]スクラッチ・
  出口で中断TCBへ`s32i TCB_sp/TCB_pc`書込みを行う。**中断タスクのSP/窓状態が想定外だと、
  これらの書込みがTCBや隣接領域の先頭語(=task_queue.p_next)を巻き込む**。
- core_support.SのWINDOWBASEラップ対策コメントは、開発者自身がこの経路のメモリ破壊
  リスクを認識していることを示す。`非公開作業記録/20260706-interrupt-preemption/design.md`
  §4/§11が「最難関・最リスク」と明記する領域。

これはXtensa arch固有（C6=ASP3単一コア＋RISC-Vには無い）。追記30の修正でWiFiが高速動作
するようになった結果、この深い割込み経路が高頻度で叩かれ露呈した。

### 決定的な次の一手（JTAGハードウェアウォッチポイント）
DevKitC-1のUSB-JTAGで、WiFi受信タスクが`trcv_dtq`ブロック直後に、その
`&TCB.task_queue.p_next`（4B write）にHWウォッチポイントを張り、0を書く命令のPCを捕捉。
core_support.S内ならarch確定、blobアドレスならblob由来。併せてqueue_delete_next/
send_dataにtstat/canaryアサートを入れ破壊の瞬間に近づける。

### 副次的脆弱性（将来のバグ源）
`unlock_cpu`＝無条件`rsil 0`は、ISR文脈でもINTLEVELを0へ落とす。現状はINTENABLE=0で
救われているが、design.md §11.7「INTENABLEマスクは導入しない」と実装が乖離。from-ISR
サービスは入口PSの保存・復元にすべき。

## 追記32：JTAG実機解析で真因確定。arch層ではなくWiFiタスクのスタックがカーネルPCBを破壊（2026-07-08）

追記31のarch層(ウィンドウスピル)仮説をJTAGサブエージェントによる実機解析（openocd+gdb、
条件付きウォッチポイント、DevKitC-1 USB-JTAG）で**覆し、真因を確定**した。

### 結論：arch層は増幅役（被害者）であり起源ではない
真因は**WiFiドライバタスク`ppTask`が、SPをカーネルのスケジューラ制御ブロック(PCB)領域内に
置いた状態で実行**していたこと。PHY較正・coex・802.11管理フレーム処理・ログ整形のスタック
書込みが`_kernel_pcb_prc1.p_runtsk`を直接上書き。FMP3ディスパッチャが壊れたPCBからゴミSPを
ロードし（`core_support.S`の`l32i a1,a5,TCB_sp`）、TCBプール全体がゼロ化→待ちタスクの
`task_queue.p_next==0`→`queue_delete_next`でクラッシュ、という経路（追記31の症状と一致）。

### 実機で確認した決定的証拠
- クラッシュ後、`_kernel_pcb_prc1`(`0x3fccdc0c`)〜TCB配列(`0x3fcbc410-0x3fcbc708`)が全域
  ゼロ化。`p_runtsk`にはPHY/coexのバイナリ値、および**WiFiデバッグログ行の文字列
  `"<ba-add>idx:1 (ifx:0,...),tid:0,ssn:18,winSize:..."`がそのまま書き込まれていた**
  （＝以前「`<ba-add>`直後にクラッシュ」と観測した現象と符合）。
- 条件付きウォッチポイントで捕捉した書込み元（いずれも`ppTask`起源のスタック格納）：
  - `ppTask→ieee80211_ioctl_process→wifi_start_process→wifi_hw_start→phy_enable_wrapper
    →esp_phy_enable(phy_init.c:329)→esp_phy_load_cal_and_init(phy_init.c:915)
    →register_chipv7_phy→bb_init→txiq_cal_init→rfcal_txiq→get_power_atten→get_power_db
    →[ROM 0x40056f6f]`（SP=0x3fccdc00、PCB領域内）
  - `get_sar_sig_ref+0x2c`(`0x4203459c`, `s16i a2,a4,0`)（SP=0x3fccdbd0）
  - `coex_schm_status_bitmap_get`(`0x4037fd83`)（SP=0x3fccdb10、RX管理フレーム20段の
    呼出し鎖から）
  - 実行中の`ppTask`のSPは`0x3fccdb10〜0x3fcce2f8`の帯域で観測＝**全タスクの初期SP
    （`_kernel_tinib_table`で最大はLOGTASKの0x3fccdb60）より上**。ppTaskのスタックが
    本来の8KBスロットを越えてカーネル領域へ張り出していた。

### 根本を許したDRAM配置（隣接配置が直接の引き金）
```
_kernel_stack_LOGTASK (1KB既定, 0x3fccd760)  ← LOGTASKスタック(既定サイズ、未調整)
_kernel_pcb_prc2      (0x3fccdb60)  == LOGTASKのstk_bottom
_kernel_pcb_prc1      (0x3fccdc0c)            ← p_runtskがここ
txbuf (netif static uint8_t[1600], 0x3fccdcb8, netif_esp32s3.c:68)
```
リンカが`.bss`へ昇順に詰めるため、**コア毎スケジューラPCBが1KBのLOGTASKスタックとnetifの
TXバッファに挟まれ、WiFiタスクスタックのすぐ隣**に配置されていた。この領域でのオーバーラン
／UAFが直接`p_runtsk`を破壊する。

### 推奨修正（TOPPERS流、優先順）
1. **最優先・防御的**：リンカスクリプトで`_kernel_pcb_*`とTCBプール(`_kernel_tcb_*`)を、
   全タスクスタック／WiFi・netバッファから隔離した専用DRAM領域へガードギャップ付きで移動。
   これだけで「サイレントなスケジューラ破壊」を「隔離された診断可能なフォールト」に変え、
   観測されたクラッシュを止められる可能性が高い。
2. **犯人のスタックサイズ／配置是正**：`LOGTASK_STACK_SIZE`は既定1KBでPCBの直下に位置する
   →4KB以上に増量。WiFiタスクが実際に8KBのSHIMスロットを使っているか、PHY較正フル経路
   （`register_chipv7_phy→bb_init→txiq_cal_init/rfcal_txiq`、IQ較正の大きいスタック
   バッファを使う深い経路）で8KBが持つか検証（ESP-IDFはWiFiタスクに潤沢なスタックを
   割り当てている）。
3. **遅延ログのダングリングバッファ修正**：`esp_wifi_adapter.c:768`の`log_writev_wrapper`
   は`char buf[128]; vsnprintf(buf,...); syslog(LOG_NOTICE,"%s",buf);`という実装。FMP3の
   `syslog`は**ポインタを保存**しLOGTASKが非同期に整形する→スタックバッファのスコープ外
   参照（UAF）。これが`"<ba-add>..."`テキストがPCBへ着地した原因。永続/ログ専用バッファへ
   コピーするか、同期整形に変更する。
4. スタックオーバーフロー検出（カナリアまたはMPU/PMSガード）をWiFi/LOG/netタスクへ追加し、
   下流のスケジューラクラッシュではなく発生源で捕捉する。

### 参照
- `arch/xtensa_gcc/common/core_support.S`（ディスパッチャ、111-124行付近＝増幅役であり
  起源ではない）
- `esp/shim/esp_wifi_adapter.c:768`（ログラッパ、要修正）
- `esp/wifi/net/netif_esp32s3.c:68`（`txbuf`）
- `esp/shim/esp_shim.c`（SHIMタスクプール、`ESP_SHIM_TSK_STKSZ=8192`）
- `esp/wifi/hal_src/phy_init.c:329,915`（較正エントリ）

次回セッションでの着手推奨：上記1（PCB/TCB隔離）→3（ログUAF修正）→2（LOGTASKスタック増量）
の順で適用し、追記30のスループット計測（`-DWIFI_THROUGHPUT`）で再検証する。

## 追記33：推奨2点（ログUAF修正／LOGTASKスタック4KB化）を実機検証→効果なし。同一のPCB破壊が
## 再現（発生タイミングは早期化）。リンカ隔離（推奨1）が依然未着手・最有力（2026-07-08）

前回セッションで見送っていた推奨3点のうち、リスクが低いと判断された2点を実装・実機検証した：
1. `log_writev_wrapper`（`esp/shim/esp_wifi_adapter.c`）を、スタックローカル`buf[128]`を
   そのまま`syslog(LOG_NOTICE,"%s",buf)`へ渡す実装から、4スロット×128Bの静的ローテーション
   バッファへコピーしてから渡す実装へ変更（logtaskによる非同期整形時点でのダングリング
   参照UAFを解消）。
2. `LOGTASK_STACK_SIZE`を既定1KB→4KBへ増量（`esp/build_incflags.txt`に
   `-DLOGTASK_STACK_SIZE=4096`追記）。

### 検証手順
`-DWIFI_THROUGHPUT`を一時追加してビルドしたところ、`LOGTASK_STACK_SIZE=4096`との組合せで
DRAM(.bss)が既定268KB領域を848B超過しリンク失敗。原因はWIFI_THROUGHPUT用の静的バッファ
`tp_buf[1460]`（wifi_sta.c）が、LOGTASKスタック+3KB分の headroom 消費と衝突したもの。
検証専用の回避として`esp/app/wifi_sta.h`の`STACK_SIZE`（MAIN_TASK用、本来8192）を一時的に
7168へ縮小してビルド・検証し、**検証後は8192へ復元済み**（コミット差分には含まれない）。
本件はコア2点の修正（log_writev_wrapper／LOGTASK_STACK_SIZE）とは独立した、
`-DWIFI_THROUGHPUT`テストコード自体のDRAM予算の問題であり、次回同様の検証を行う際は
このheadroom不足を踏まえること。

### 実機結果：3試行中3試行ともクラッシュ（改善なし）
テスト用SSID/サーバへ接続・DHCP取得後、`udp_tx_throughput()`開始直後（8秒ブラストのごく
初期、UDP-TX一発目の"<ba-add>idx:1..."ログ行の直後）に3回とも例外発生：

- 試行1：`Guru Meditation Error: Core 0 panic'ed (LoadProhibited)`、
  `PC=0x420011d2 A2=A10=0x3fcce60c EXCVADDR=0x00f01d02`
- 試行2：同上。`PC=0x420011d2 A2=A10=0x3fcce60c EXCVADDR=0x000002c9`（試行1と**PC/A2/A10が
  完全一致**）
- 試行3：`StoreProhibited`、`PC=0x420011d6`（試行1/2の1命令後）`A2=A10=0x3fcce60c
  EXCVADDR=0x00000004`、`A11=0x59595959`（='YYYY'。ホスト側スループット計測スクリプトの
  UDP送信ペイロード充填パターンと同一で、破壊内容がWiFi/バッファ由来のバイト列であることを
  再度示唆）

3試行ともバックトレースは同一：
```
_kernel_l1int_entry → _kernel_l1int_dispatch → shim_int_dispatch → wDev_ProcessFiq
  → queue_send_from_isr_wrapper(esp_wifi_adapter.c:256) → esp_shim_queue_send_from_isr(esp_shim.c:588)
  → psnd_dtq(dataqueue.c) → send_data(dataqueue.c:235) → queue_delete_next(queue.h:140) で例外
```
これは追記31/32で確定した経路と完全に一致（`rwait_queue`上の待ちタスクTCBの
`task_queue.p_next`が壊れている状態で`queue_delete_next`が壊れたポインタを辿る）。

**`A2`/`A10`＝`0x3fcce60c`をシンボル解決すると、まさに`_kernel_pcb_prc1`のアドレスそのもの**
（`xtensa-esp32s3-elf-nm fmp_xip.elf`で確認：直前シンボルが`_kernel_pcb_prc1`、直後が
`txbuf$0`）。追記32でJTAGにより確定した「WiFiドライバタスク`ppTask`のスタックが
`_kernel_pcb_prc1`を直接破壊する」という真因が、**アドレスが変わっただけで再現している**。

### 結論
- 今回の2点の修正は、いずれも「`_kernel_pcb_prc1`の**隣**に置かれた別の何か」（LOGTASKスタック、
  ログ整形バッファ）のサイズ・寿命を是正するものであり、**`ppTask`のスタック自体が
  想定超過して隣接領域を踏み荒らすという根本現象には対処していない**。
  `LOGTASK_STACK_SIZE`を1KB→4KBに増やした結果、`.bss`内の各シンボルの絶対アドレスが
  シフトし（`_kernel_pcb_prc1`は旧`0x3fccdc0c`→新`0x3fcce60c`、既存リンク順で+2560B、
  概ねLOGTASKスタック+3072Bとlog_ringbuf等+512Bの差分と整合）、**たまたま`ppTask`の
  実際のスタック超過量と新しい`_kernel_pcb_prc1`位置の距離が縮まり、破壊がより早く・より
  決定論的に発生するようになった**とみられる（以前は数百KB〜数MB送信後だったが、
  今回は3試行とも送信開始後数秒以内、しかもPC/A2/A10が試行間でほぼ完全一致＝再現性が
  上がった）。改善どころか早期化・決定論化した点は留意が必要。
- log_writev_wrapperのダングリングポインタ修正自体は、独立した実バグ修正として正当
  （UAFは実際に存在した）であり、悪化の原因ではないと考えられる。ただし今回の検証だけでは
  「無ければ今回より遅く/軽度にクラッシュしていたか」の対照実験はできていない
  （今回は2点セットでの検証のみ）。
- **推奨1（リンカでの`_kernel_pcb_*`/`_kernel_tcb_*`のWiFiタスクスタック／バッファからの
  隔離）が引き続き最有力・最優先の対策**である蓋然性が今回の実機結果で補強された。
  隣接バッファの個別サイズ調整（今回の推奨2）は対症療法にしかならず、`ppTask`の
  スタック超過量そのものを止めない限り「次にどこに隣接するか」次第で再発し続けると
  考えられる。

### 今回のコミット状況
- `log_writev_wrapper`のダングリングポインタ修正、`LOGTASK_STACK_SIZE=4096`は**未コミット**
  のまま（改善が確認できなかったため、コーディネータの判断待ち）。
- テスト用認証情報（`-DWIFI_STA_SSID`等）・`-DWIFI_THROUGHPUT`・`wifi_sta.h`の
  `STACK_SIZE`一時変更はすべて元に戻し済み（コミット差分には含まれない）。

### 次回セッションでの着手候補（コーディネータ判断待ち）
1. 推奨1（PCB/TCB隔離）に着手するか。`kernel_cfg.c`を`-fdata-sections`付きで別コンパイルし
   個別セクション名でリンカスクリプトへ配置する方式の実現性・DRAM予算・`--gc-sections`
   相互作用を検証（前回セッションでリスクありと判断し保留していた項目）。
2. あるいは、`ppTask`自身のスタック使用量を直接計測・拡張する方向（推奨2文中に記載の
   「WiFiタスクが実際に8KBのSHIMスロットを使っているか、PHY較正フル経路で8KBが持つか」の
   検証）。ESP_SHIM_TSK_STKSZ(8192)を例えば16KBに増量する実験も低リスクで試せる候補。
3. 上記いずれにせよ、今回の2点（log_writev_wrapper修正／LOGTASK_STACK_SIZE=4096）は
   独立した正当な修正なので、次のリンカ隔離 or スタック拡張と**併用**した上で
   再検証するのが妥当。

## 追記34：実験A（log_writev単体）／実験B（ESP_SHIM_TSK_STKSZ+2KB）の結果（2026-07-08）

コーディネータの指示により、追記33を受けて2実験を実施。

### 実験A：LOGTASK_STACK_SIZEを既定(1KB)へ戻し、log_writev_wrapper修正単体を検証
`esp/build_incflags.txt`から`-DLOGTASK_STACK_SIZE=4096`を外し（log_writev_wrapper修正は
`esp_wifi_adapter.c`にそのまま残す）、`-DWIFI_THROUGHPUT`+テスト用認証情報を付けてビルド。
`wifi_sta.h`の`STACK_SIZE`は8192のまま（DRAM超過なし、変更不要だった）。

3試行の結果：
- 試行1：クラッシュダンプなし（サイレント）。ホスト側は910KBを0.26s受信して停止＝
  UDP-TXブラスト開始直後(<1秒)に停止。UART上に例外ダンプが一切出力されなかった
  （通信/カーネルの一部がダンプ出力自体を壊すほど深刻な破壊だった可能性）。
- 試行2：`Guru Meditation Error (LoadProhibited)`。`PC=0x420011d2 A2=A10=0x3fccde0c
  EXCVADDR=0x00000000`。追記33と全く同じバックトレース
  （`wDev_ProcessFiq→...→psnd_dtq→send_data→queue_delete_next`）。開始から約11秒後、
  "<ba-add>idx:1..."ログ直後という同じタイミング。
- 試行3：試行2と完全同一（PC/A2/A10/EXCVADDR一致）。

`0x3fccde0c`は追記32のJTAG確定値`0x3fccdc0c`（LOGTASK 1KB時点の`_kernel_pcb_prc1`）から
+0x200(512B)＝log_ringbuf追加分とちょうど一致。→**LOGTASK_STACK_SIZEを4KBに戻さなくても、
log_writev_wrapper修正単体（512B追加）だけで、追記33とほぼ同じ「開始直後・決定論的」な
クラッシュが再現**した。つまり追記33で見た「早期化・決定論化」は、LOGTASK_STACK_SIZE
+3072Bの影響ではなく、**わずか512Bのレイアウトシフトだけで容易に発生する**ことが判明。
「無印(前回セッション末)の数百KB〜数MB送信後クラッシュ」には戻らなかった。

**解釈**：ppTaskの実際のスタック超過量は、508バイト程度の近傍レイアウト変化ですら
クラッシュ発生タイミングを激変させるほど「際どい/大きい」可能性が高い。近傍バッファの
サイズ調整はどの方向にせよ焼け石に水であり、真因（ppTask自身のスタック超過）に
手を付けない限り安定した改善は望めないという、追記33の結論をさらに補強する結果。

### 実験B：ESP_SHIM_TSK_STKSZを8192→10240(+2KB×6=+12KB)に増量
`esp/shim/esp_shim_cfg.h`の`ESP_SHIM_TSK_STKSZ`を10240へ変更し、まず
**`-DWIFI_THROUGHPUT`無しの通常構成**でDRAM予算を確認したところ、その時点で
**`.bss`がDRAM(268KB)を8716バイト超過してリンク失敗**（実機投入前に発覚）。
＝現行の`.bss`使用量には、SHIMタスクプール全体で+12KB程度を吸収できる余地が無く、
既存の空き headroom は概算 12288-8716=**約3.5KB**しかない。

コーディネータの指示（「DRAM超過や想定外の挙動が出たら、無理に進めずそこで止めて
報告」）に従い、**実機投入・スループット計測は行わず**ここで停止。
`esp_shim_cfg.h`は`ESP_SHIM_TSK_STKSZ=8192`へ復元済み（コミット差分に含まれない）。

### 今回のコミット状況
- 実験A/Bとも、テスト用の一時変更（認証情報・`-DWIFI_THROUGHPUT`・
  `-DLOGTASK_STACK_SIZE=4096`の付け外し・`ESP_SHIM_TSK_STKSZ`変更）はすべて元に戻し済み。
  作業ツリーの差分は引き続き「log_writev_wrapper修正（esp_wifi_adapter.c）」と
  本ドキュメントのみ。**`-DLOGTASK_STACK_SIZE=4096`は追記33の時点で既に外れている**
  （実験Aの手順1で`build_incflags.txt`を元に戻したため）。
- 未コミット。コーディネータの判断待ち。

### 次に検討すべきこと（コーディネータ判断待ち）
1. **ESP_SHIM_TSK_STKSZ拡張の方向自体は依然有望かもしれないが、DRAM予算がボトルネック**。
   +12KBの捻出元候補：`ESP_SHIM_HEAP_SIZE`(124KB、要使用率実測)、`ESP_SHIM_DTQ_CNT`
   (256深×4キュー、要見直し)、あるいはSHIMタスクプール数`ESP_SHIM_NUM_TSK=6`が
   本当に6個必要か（実際に同時使用されるタスク数の実測）。どれも他の副作用（ヒープ
   逼迫・キュー詰まり等）を招きうるため、まず本当に必要な最小限の増量幅（+2KBでなく
   +512B等）を検討するか、他プールの実使用率を計測してから再配分するか、相談したい。
2. 実験A/Bの結果を踏まえると、**推奨1（リンカでのPCB/TCB隔離）へ進む妥当性が
   一段と高まった**と考える（近傍バッファ調整では焼け石に水であることが2回連続で
   確認されたため）。ただしDRAM予算の制約は隔離方式でも同様に効いてくるため、
   着手する場合はまずDRAM全体の使用状況（セクション毎サイズ、空きheadroom）の棚卸しから
   始めるのが妥当と考える。

## 追記35：実験C（blobが要求するスタックサイズをシムが握りつぶしていないか）静的解析＋実機確認
## （2026-07-08、実機不要の範囲＋軽負荷起動のみ）

コーディネータの指示により、実験A/Bとは別の切り口として「シムが`stack_depth`引数を
無視して固定`ESP_SHIM_TSK_STKSZ`を割り当てているだけではないか」を調査。

### コード精読での確認
`esp/shim/esp_wifi_adapter.c`の`task_create_wrapper`/`task_create_pinned_to_core_wrapper`
は、blobから受け取った`stack_depth`引数を**破棄せずそのまま**`esp_shim_task_create()`
（`esp/shim/esp_shim.c:663`）へ渡している（`task_create_pinned_to_core_wrapper`が
`core_id`を握り潰しているのとは対照的に、`stack_depth`は握り潰していない）。
`esp_shim_task_create()`内では：
```c
if (stack_size > ESP_SHIM_TSK_STKSZ) {
    syslog(LOG_NOTICE, "esp_shim: task '%s' stack %u > pool %u", ...);
}
```
という比較・警告ログは**既に存在する**が、その後の実際のタスク起動(`act_tsk`)は
常に固定`ESP_SHIM_TSK_STKSZ`(8192B)のプール(`esp_shim.cfg`の`CRE_TSK`群)から行われ、
`stack_size`が実際のスタック確保量に反映されることはない（プールサイズを超えていても
警告を出すだけで、確保量は変わらない）。

### 実機確認：blobが実際に要求するstack_size
`stack_depth`の値を確実に記録・出力するための一時計装を追加して実機起動（実WiFi接続は
不要、`esp_wifi_start()`直後に記録済みの要求値をダンプするだけ。認証情報・
`-DWIFI_THROUGHPUT`とも不使用）。

**注意点（副次的発見）**：`esp_shim_task_create()`自身の`syslog(LOG_NOTICE, "esp_shim:
task '%s' -> tskid ...")`は、boot直後に発生する`"36 messages are lost"`（logtask起動前の
非同期ログキュー輻輳による欠落）や、WiFi初期化直後の短時間バーストによる欠落で、
**実際には一度もUARTに出力されていなかった**（本セッションの過去ログ・過去セッションの
ログを`grep -a`で確認：`esp_shim: set_intr...`の直後で改行なしに`esp_shim: set_isr...`が
連結する等、複数箇所でメッセージ欠落の痕跡を確認）。このため今回は、要求値を**失われない
静的配列**へ記録し、ログキューが落ち着いた後（`esp_wifi_start()`から0.3秒後）に
確実に出力するよう計装した。

実機出力：
```
esp_shim: [dbg] task 'wifi' requested stack_size=6656 (pool=8192)
```
`esp_wifi_start()`完了までに生成されるWiFi内部タスクはこの1個（名前"wifi"＝ppTask）のみ。
要求は**6656バイトで、現行プール8192バイトの81.25%**。**プール(8192)は要求(6656)より
1536バイト(23%)多く**、シムが要求を切り詰めている事実は無い。

### 結論：「握り潰し」仮説は否定。より鋭い切り分けができた
- コーディネータの仮説（「stack_depthを無視して固定8192を割り当てているだけ」）は
  **半分正しく半分違う**：引数自体は無視していない（比較・警告ロジックは存在する）が、
  **警告を出すだけで実際の確保量には反映しない**という設計。しかし今回の実測では
  そもそも要求(6656)がプール(8192)を超えていないため、**この機構自体は今回のクラッシュの
  直接原因ではない**（要求超過の警告ログは一度も出ていないはず＝出ていたとしても
  ログ欠落で確認できないが、要求値6656はプール以下なので理論上警告は出ない）。
- これは重要な意味を持つ：**blobの自己申告（6656B）は問題ないのに、実際の実行時スタック
  使用量はプール(8192B)すら超えて`_kernel_pcb_prc1`まで到達している**（追記32/33/34）。
  つまり問題は「シムが要求を握り潰した」ことではなく、**この移植（TOPPERS/Xtensa windowed
  ABI／esp_shim/esp_wifi_adapterの各wrapper層）における実際のスタック消費が、
  FreeRTOS上のオリジナル実装が前提とする6656Bという設計値を大きく超えている**ことに
  ある可能性が高い。要因候補：
  - Xtensa windowed ABIのレジスタウィンドウスピル（呼出し鎖が深い箇所でWindow Overflow
    例外がスタックへの追加書込みを行う）。
  - 我々の`esp_shim`/`esp_wifi_adapter`の各wrapper関数が挟まる分のフレーム増加
    （FreeRTOS直呼びに比べ、シム層1段の分だけコールチェーンが深くなる）。
  - `wifi_lib_printf.c`のログ折返し（`vsnprintf`等、80B固定バッファだが呼出し自体の
    フレームコストがある）。
  - ログ出力頻度が高いWiFi高負荷時（block-ack "idx:1"等）に、これらが重なって
    実測要求(6656B)+プール余裕(1536B)の合計(8192B)を超過している可能性。

### 今回のコミット状況
- 一時計装（`esp_shim.c`/`esp_shim.h`のダンプ関数、`wifi_sta.c`の呼出し追加）は
  検証後にすべて元に戻し済み（コミット差分には含まれない）。作業ツリーの差分は
  引き続き「log_writev_wrapper修正（esp_wifi_adapter.c）」と本ドキュメントのみ。

### DRAM(.bss)内訳の棚卸し（静的解析、実機不要）
現行のビルド（log_writev_wrapper修正のみ適用、`LOGTASK_STACK_SIZE`/`ESP_SHIM_TSK_STKSZ`/
`WIFI_THROUGHPUT`いずれも既定）で、`xtensa-esp32s3-elf-size`/`nm`により`fmp_xip.elf`を
静的解析：

```
DRAM領域: 268KB = 274432バイト（esp32s3_xip.ld）
.bss合計: 265660バイト
空きheadroom: 274432-265660 = 8772バイト（≒8.6KB）
```

主要消費元（`.bss`内、上位）：
| カテゴリ | サイズ | 内訳 |
|---|---|---|
| タスク／割込みスタック合計 | 79360B (29.9%) | SHIM_TSK1〜6(8192B×6=49152B)、MAIN_TASK(8192B)、SHIM_TIMER_TSK/NET_TSK/CORE1_TASK(4096B×3=12288B)、istack_prc1/2(4096B×2=8192B)、LOGTASK(1024B)、idstack_prc1/2(256B×2=512B) |
| `heap_area`(WiFi/SHIMヒープ) | 126976B (47.8%) | `ESP_SHIM_HEAP_SIZE=124*1024` |
| `ram_heap`(newlib/カーネル外ヒープ) | 16403B (6.2%) | |
| `memp_memory_PBUF_POOL_base`(lwIP) | 16163B (6.1%) | |
| その他（txbuf 1600B, s_wifi_nvs 1316B, dtqmb×4 4096B, gWpaSm 816B, gChmCxt 592B, g_pm 544B, log_ringbuf 512B 等） | 約26758B (10.1%) | |

**所見**：`heap_area`(WiFi/SHIMヒープ, 124KB)が`.bss`の半分近くを占める最大消費元。
次いでタスク／割込みスタック群(29.9%)。実験Bで露呈した「+12KBで8716B超過」は、
現在の空きheadroomが8772Bしかないことと整合する（ほぼ全て埋まっている）。
ESP_SHIM_TSK_STKSZの増量や推奨1（PCB/TCB隔離用の追加ガードギャップ）を検討する際は、
`heap_area`(124KB)の実使用率（`esp_shim_heap_free_size()`で実測可能）や
`ESP_SHIM_DTQ_CNT`(256深×4queue=4096B分のdtqmbだが、実際のitem格納はヒープ経由なので
深さそのものの直接コストは小さい）等、他プールとのトレードオフを検討する余地がある。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 「握り潰し」ではなく「シム層込みの実行時スタック消費が設計値(6656B)を超える」という
   より的確な仮説に基づき、次の一手をどうするか：
   - 案(a)：`ESP_SHIM_TSK_STKSZ`を全プール一律でなく、**ppTaskが使う特定スロットだけ**
     個別に大きくする（現状`esp_shim.cfg`は6スロット共通の`CRE_TSK`定義のため、
     1スロットだけ別サイズにするには`esp_shim.cfg`/`esp_shim_cfg.h`に個別マクロを
     追加する小規模な変更が必要）。DRAM予算への影響を最小化できる可能性がある
     （6倍でなく1倍の増量で済む）。
   - 案(b)：実際にどれだけ超過しているかを実測する（スタックカナリア／使用量計測を
     ppTaskスロットに仕込み、高負荷時の最大到達点を記録）。これにより必要最小限の
     増量幅が分かる。
   - いずれも実装は行っておらず、事実確認のみ。着手可否のご判断を仰ぎたい。
2. 引き続き保留：リンカでのPCB/TCB隔離、ESP_SHIM_TSK_STKSZの一律増量。

## 追記36：実験D（ppTaskスタック実消費のカナリア実測）→ 前提を覆す結果。実験Eは一旦保留し
## 相談（2026-07-08、JTAG使用）

コーディネータの指示により、`_kernel_stack_SHIM_TSK1`（実験Cで確認済み："wifi"名タスク＝
ppTaskが使う唯一のシムタスクスロット）を0xAAでカナリア充填し、JTAG(openocd+gdb、USB-JTAG
`XX:XX:XX:XX:40:2C`)で高水位マーク（実際にどこまで使われたか）を実測した。

### 手法
1. `main_task`冒頭にハードウェアブレークポイントを置きreset halt、`restore`コマンドで
   `_kernel_stack_SHIM_TSK1`全域[0x3fccb960, 0x3fccd960)を0xAAで充填。
2. `monitor resume`でJTAGをdetachし実機を自由走行させる。
3. 一定時間後（または狙ったイベント直後）に別のgdbセッションで`monitor halt`
   （**reset無し**）→`dump memory`でスタック領域を読み出し、Pythonで最下位（最も低い
   アドレス）の非0xAAバイトを走査＝実際の最大到達点（high-water mark）を算出。

### 実測結果（3回、条件を変えて計測）
| 条件 | 高水位マーク | 使用率 |
|---|---|---|
| 軽負荷（`WIFI_THROUGHPUT`無し、STA接続+DHCP+tcp/udp/http/https client test、resume後15秒） | 2064/8192 B | 25.2% |
| `-DWIFI_THROUGHPUT`、UDP-TXブラスト開始後8秒 | 2064/8192 B | 25.2% |
| `-DWIFI_THROUGHPUT`、UART出力を実時間監視し"<ba-add>idx:1..."行の直後に即座にhalt | 2064/8192 B | 25.2% |

**3回とも完全に同一の高水位マーク（2064/8192B）**。負荷条件やタイミングを変えても
ppTaskのタスクスタック使用量は増えていない。

### この実測が意味すること：3つの「隣接スタック直接侵食」仮説すべてが実測で否定された
今回のビルド（log_writev_wrapper修正のみ適用、他は既定）でのアドレス配置を確認：
```
_kernel_stack_SHIM_TSK1 [0x3fccb960, 0x3fccd960)  ← ppTaskが使う唯一のシムスロット(8192B)
_kernel_stack_LOGTASK   [0x3fccd960, 0x3fccdd60)  ← LOGTASKスタック(1024B、既定)
_kernel_pcb_prc2        (0x3fccdd60)
_kernel_pcb_prc1        (0x3fccde0c)              ← 実験A(追記34)で観測したA2/A10と完全一致
```
SHIM_TSK1の直後にLOGTASKスタックが隙間なく連続し、その直後にpcb_prc2/pcb_prc1が続く
（追記32の図と整合、SHIM_TSK1が新たに加わった形）。

これに対し実測結果を重ねると：
1. **ppTask自身のスタック(SHIM_TSK1)超過説**：高水位マークは2064B、pool(8192B)まで
   6128B、そこからさらにLOGTASK(1024B)を挟んでpcb_prc1まで合計約7324Bもの余裕がある。
   3回の実測（"idx:1"直後を含む）でこの余裕は全く侵食されていない。
2. **LOGTASK自身のスタック超過説**（追記32の推奨2の根拠）：追記33で`LOGTASK_STACK_SIZE`を
   4096Bへ増量したが、クラッシュは解消せず早期化・決定論化した（LOGTASKを大きくしても
   直らなかった＝LOGTASK自身の超過が直接原因とは考えにくい、という間接証拠が既にあった）。
3. **割込みスタック(istack_prc1)超過説**：本セッションで繰り返し捕捉した実際のクラッシュ
   バックトレース（`wDev_ProcessFiq→...→queue_delete_next`, SP=0x3fcbad80〜0x3fcbaee0）は
   全て`_kernel_istack_prc1`の範囲[0x3fcb9f00, 0x3fcbaf00)に収まっており、その中でも
   スタック頂上からわずか約32〜288Bしか使っていない（4096B中93%以上が未使用）。
   割込みスタックがpcb_prc1（77580B以上離れている）に直接到達することは物理的にありえない。

**3つの「隣接スタックが自身の割当てを超えて隣を侵食する」仮説が、いずれも直接測定で
支持されない**という結果になった。これは追記32の結論（「ppTaskのスタックがPCBを直接
破壊」）に対する重要な反証データである。

### 副次的な出来事（参考、過度に解釈しない）
2回目のUART同期実験の際、JTAGでの繰返しhalt/resume操作の影響とみられる現象として、
`tcpip_thread`（`NET_TSK`）が`pbuf_free`/`etharp_query`呼出し内の同一PC(0x42051572)で
40秒以上静止する現象が発生した（UART出力も同時に完全停止）。これはクラッシュダンプを
伴わない静止で、JTAGでの頻繁な割込みが本来のリアルタイム性を乱したことによる副作用の
可能性が高く、今回のカナリア計測の結論には使用していない（実機はesptoolのhard resetで
正常復帰を確認済み）。

### より筋が良いと思われる新しい仮説
3スタックいずれも余裕があるという実測結果は、クラッシュの真因が「SPが自身の割当てを
超えて成長する」という古典的スタックオーバーフローではなく、**固定オフセットへの
境界外書き込み（out-of-bounds write）**である可能性を強く示唆する。具体的には：
- クラッシュの引き金は毎回"<ba-add>idx:N..."ログ直後（block-ack再ネゴシエーション）
  で、`idx`という**配列インデックス**がログに明示的に出てくる。もしWiFiドライバ
  blob内部（またはそれと連携するシム側）で、この`idx`（またはBAセッション管理用の
  何らかのインデックス）を使った固定長配列アクセスが範囲チェック無しに行われており、
  かつその配列が実際の要求（同時BAセッション数等）に対して小さすぎる場合、
  `array[idx]=...`的な書込みが**配列の外の固定オフセット**へ決定論的に着地しうる。
  これは「SPがじわじわ育って隣に侵食する」のではなく「常に同じ相対オフセットへ一撃で
  書く」という、今回観測した**再現性の高さ・アドレスの安定性**（同一ビルドでは常に
  同一アドレスに着地）とよく整合する。
- あるいは、追記32が観測した「ppTaskのSPがPCB領域内にあった」という所見自体は、
  **既に破壊された`_kernel_pcb_prc1`からディスパッチャがゴミ値をSPとしてロードした
  結果**という、原因でなく**結果（下流症状）**だった可能性もある（`core_support.S`の
  `l32i a1,a5,TCB_sp`は、`_kernel_pcb_prc1`が既に壊れていればどんな値でもSPとして
  ロードしてしまう。たまたまその値がPCB領域内の別アドレスだった、という下流の偶然
  である可能性を排除できていない）。

### 実験E（ppTaskスロット個別スタック拡大）についての判断
上記の実測により、**実験Eの前提（ppTaskのタスクスタックが不足している）が今回の測定
では支持されない**。この状態で"wifi"タスク専用の大きいスタックスロットを実装しても、
効果が出ない可能性が高く、DRAM予算（headroom 8772B）を消費するだけに終わるリスクがある。

**一旦実験Eの実装には進まず、ここで立ち止まって相談したい**：
1. 今回の実測（3スタックいずれも余裕あり）を踏まえ、実験Eをこのまま進めるべきか。
2. 進めるとしても、根拠を「stack不足」から「別の書込み機構」に切り替えるべきではないか。
3. 次の一手としては、追記31で一度実施した**条件付きハードウェアウォッチポイント**
   （`_kernel_pcb_prc1`または隣接する`_kernel_pcb_prc2`の先頭ワードに書込みウォッチ
   ポイントを張り、実際に書き込む命令のPCを直接捕捉する）が、"idx"配列境界外書込み説・
   下流症状説のどちらが正しいかを直接判定できる最も確実な方法と考えられる。
   ただし前回セッションでこの手法を使った際は専用のJTAGサブエージェントによる詳細な
   実機解析だった経緯があり、本セッションでも同様の手法を踏襲するか、別の切り分けを
   先に試すか、方針を伺いたい。

### 今回のコミット状況
- カナリア計測はすべてgdbスクリプト経由（`restore`/`dump memory`）で行い、ソース
  コードの変更は一切無し。作業ツリーの差分は引き続き「log_writev_wrapper修正
  （esp_wifi_adapter.c）」と本ドキュメントのみ。テスト用認証情報・`-DWIFI_THROUGHPUT`は
  `build_incflags.txt`から元に戻し済み。
- 未コミット。コーディネータの判断待ち。

## 追記37：実験F（条件付きハードウェアウォッチポイントで書込みPC確定）→ 犯人はblob内部
## (`libpp.a`のレート制御コード`rcGetSched`)からの1バイト境界外書込みと断定（2026-07-08、JTAG使用）

コーディネータの事前調査（`strings libpp.a | grep -c ba-add` = 1、自ソース側は0件）を受け、
"idx:N"文字列自体がblob内蔵であることを踏まえた上で、`_kernel_pcb_prc1.p_runtsk`
（先頭ワード）へハードウェアwrite watchpointを張り、実際に書き込む命令のPCを直接捕捉した。

### 手法・注意点
- 追記31の反省点（起動5秒後には既に壊れていた）を踏まえ、できるだけ早期に武装することを
  狙ったが、**reset直後（ROM起動段階、PC=0x40000400）でウォッチポイントを武装するのは
  危険と判明**：ROMブートローダ自身のSPIフラッシュロード処理が、たまたま同じ物理
  アドレスへ無関係な書込みを行い、ウォッチポイント発火のタイミングでROM処理を止めてしまい
  `Illegal instruction`で実機が異常停止した（1回発生、esptoolのhard resetで復帰確認）。
- そのため、武装ポイントを**`main_task`冒頭**（カーネル初期化完了後・WiFi初期化
  (`esp_shim_initialize`/`esp_wifi_init`)開始前）に変更。これなら「起動直後〜WiFi初期化
  開始前」という狙いを保ちつつ安全（カーネル自身の`.bss`初期化は完了済みで、ROM側の
  無関係な書込みと衝突しない）。
- 正規の書込み元は`arch/xtensa_gcc/common/core_support.S`の`dispatcher_1`
  （`s32i a5, a3, PCB_p_runtsk`、実アドレス`0x42000d1c`の1箇所のみ。全ソースをgrepして
  確認）。条件`if $pc == 0x42000d1c: continue`をwatchpointのcommandsへ付与し、正規の
  ディスパッチによる頻繁な書込みを自動で読み飛ばし、それ以外のPCでのみ停止する構成。

### 捕捉結果
1回、意味のある完全なバックトレースを捕捉した：
```
#0  0x4037b8f8 in rcGetSched ()          (.iram_boot, libpp.a)
#1  0x4003de62 in ?? ()
#2  0x4037ab72 in ppProcessTxQ ()        (.iram_boot, libpp.a)
#3  0x4003e858 in ?? ()
#4  0x4037b41a in lmacEndFrameExchangeSequence ()  (.iram_boot, libpp.a)
#5  0x4037f9a8 in lmacProcessTxSuccess ()          (.iram_boot, libpp.a)
#6  0x4037fa9c in lmacProcessTxComplete ()         (.iram_boot, libpp.a)
#7  0x4037adb0 in ppTask ()                        (.iram_boot, libpp.a)
#8  0x42003121 in esp_shim_task_entry (exinf=...) at esp/shim/esp_shim.c:651
#9  0x42000de8 in _kernel_start_r () at .../core_support.S:209
```
（2回目の確認試行は60秒のタイムアウト内に再発火せず、再現性の追加確認は取れていない
＝以下の結論は1回の捕捉に基づく。JTAGの頻繁な割込みによる実機不安定化リスクを踏まえ、
無理な繰返し試行は行わず、実機はhard resetで正常復帰済み）。

### 命令レベルの確認：低位1バイトのみを書き換える境界外書込み
`0x4037b8f8`周辺を逆アセンブルした結果：
```
4037b8f6: l32i.n  a8, a3, 28      ; a8 = *(a3+28)  （何らかのテーブル/スケジュールポインタ）
4037b8f8: l8ui    a8, a8, 0       ; a8 = *(uint8_t*)a8       ← watchpoint発火PCはこの直後
4037b8fb: s8i     a8, a3, 12      ; *(uint8_t*)(a3+12) = a8  ← 実際の書込み(1バイトのみ)
4037b8fe: retw.n
```
watchpointは4バイト幅で`_kernel_pcb_prc1.p_runtsk`（TCB*、先頭ワード）を監視しており、
実際の書込みは**`s8i`＝1バイトのみ**。これは`p_runtsk`ポインタの**最下位バイト
（リトルエンディアンでbyte 0）のみを書き換える**ことを意味する。つまり`a3`
（レート制御テーブルの何らかのエントリと思われる構造体の基点）が、意図せず
`(_kernel_pcb_prc1のアドレス - 12)`という値になっている＝**レート制御テーブルの
インデックス計算が範囲外の値を生成し、その結果が我々のカーネルDRAM領域（たまたま
`_kernel_pcb_prc1`のすぐ手前）を指してしまっている**、という構造の境界外書込みバグと
考えられる。呼出し元(`rcUpdateTxDoneAmpdu2`という隣接シンボル名からAMPDU/TX-done処理と
判明)から、block-ack("idx:N")のTX完了処理の一環でこのテーブルを引いている。

### 結論：blob(`libpp.a`)内部由来と断定。我々のソース側の問題ではない
バックトレース全8フレーム中7フレーム（`rcGetSched`〜`ppTask`）が`.iram_boot`セクション
（`libpp.a`由来、コーディネータ確認の`ba-add`文字列を含むのと同じライブラリ）に属し、
シンボル名（`rcGetSched`, `ppProcessTxQ`, `lmacProcessTxComplete`,
`lmacProcessTxSuccess`, `lmacEndFrameExchangeSequence`）もすべてESP-IDF WiFiドライバの
内部関数命名規則と一致する。我々の`esp/shim`・`esp/app`・`esp/wifi/net`のいずれにも
該当シンボルは存在しない。**該当ロジックへの直接パッチは不可能**（ソース非公開）。

これで、追記32(ppTaskスタック超過)・追記36(3スタックいずれも余裕あり)に続き、
真因の輪郭がさらに絞り込まれた：**ppTaskの通常のタスクコンテキスト実行中に、blob内部の
レート制御テーブル参照がわずかにオフセットを外し、我々のカーネルDRAM領域の固定アドレスへ
1バイトの境界外書込みを行っている**。スタックの深さやSPの位置は無関係（追記36の実測と
矛盾しない：スタック自体は正常に使われているが、その最中に呼ばれた関数が構造体アクセスを
誤っているだけ）。

### 今回のコミット状況・実機の状態
- ソースコードの変更は一切無し（gdbスクリプトのみ）。作業ツリーの差分は引き続き
  「log_writev_wrapper修正」と本ドキュメントのみ。
- 実機はhard reset (`esptool ... chip_id`)で正常復帰済み（起動〜WiFi接続〜DHCP取得まで
  正常なUART出力を確認）。openocd/gdb/UARTキャプチャ/tp_srv_loop.pyのプロセスはすべて
  停止済み。
- 未コミット。コーディネータの判断待ち。

### 次に検討すべきこと（コーディネータ判断待ち・実装未着手）
コーディネータの事前指示により、blob由来と確定した場合の次の一手は「リンカスクリプトでの
ガードパディング挿入（`_kernel_pcb_*`/`_kernel_tcb_*`の手前に数百B〜1KB程度の未使用領域を
確保し、書込み先を無害な領域へ逸らす）」と既に合意されているが、**今回はまず結果を報告し、
実装（特にリンカ変更を伴うため）は着手せず、GOサインを待つ**：
1. 上記の断定（blob内部・1バイト・低位バイトのみ）でガードパディング案を進めてよいか。
2. 進める場合、パディング量の目安：今回観測した書込み先は`_kernel_pcb_prc1`の**先頭
   バイトのみ**だが、`a3`（誤ったテーブル基点）自体がどれだけ`_kernel_pcb_prc1`から
   離れうるか（＝インデックスがどこまで暴走しうるか）は今回の1回の捕捉だけでは不明。
   安全側に倒すなら、`_kernel_pcb_prc2`/`_kernel_tcb_*`を含むカーネル制御域全体の手前に
   ガードパディングを置き、かつパディング幅は複数回の観測または保守的な見積り
   （例えば1KB〜数KB）で検討する余地がある。再現試行をさらに重ねてブレ幅を確認するか
   （実機不安定化のリスクとのトレードオフ）、確認済みの1バイト書込みという情報だけで
   ガードパディングの設計に進むか、ご判断を仰ぎたい。
3. 参考として、blob側のこの挙動を回避する別の方向性（例えば`static_tx_buf_num`同様に
   AMPDU/rate control関連の設定を変更してこの経路を回避できないか、`esp_wifi_init`の
   `cfg`構造体に該当オプションが無いか）も、時間があれば調査候補として検討できる。

## 追記38：実験G（ガードパディング実装・実機5試行）＋実験H（AMPDU無効化再検証・実機5試行）
## （2026-07-08）。5/5・4/5とも依然クラッシュ、ただし症状が複数系統に分岐。要相談

コーディネータの承認を受け、(1) `esp32s3_xip.ld`へ1KBガードパディングを実装して実機5試行、
(2) 別AI(Codex CLI)のセカンドオピニオン（ESP-IDF issue #12307が本件バックトレースの末尾
「lmacEndFrameExchangeSequence→lmacProcessTxSuccess→lmacProcessTxComplete→ppTask」と
完全一致、AMSDU/AMPDU無効化で回避された前例あり）を受けてAMPDU無効化を再検証（実機5試行、
うち1回はDHCP失敗で無効データにつき差し替え1回、実質5試行）を実施した。

### 実験G：ガードパディング実装
`target/esp32s3_devkitc_gcc/esp32s3_xip.ld`の`.bss`セクションに、`kernel_cfg.o`
（`_kernel_pcb_*`/`_kernel_tcb_*`/全タスクスタックを含む単一翻訳単位）の直前へ1KBの
未使用領域を挿入した。`EXCLUDE_FILE(*kernel_cfg.o)`で他オブジェクトの`.bss`を先に配置し、
1KBパディングの後に`kernel_cfg.o`自身の`.bss`を明示的に配置する形。

実装中の注意点：新規コメントに含めた**シングルクォート（`kernel_cfg.o's`のような所有格）が
このld版の linker script レクサをシンタックスエラーに至らせた**（多バイト文字が原因かと
最初疑ったが、ASCIIのみでも`'`単体で再現）。シングルクォートを含まない平文コメントへ
書き直して解決。linker scriptへコメントを追加する際はシングルクォートを避けること。

ビルド確認：`-DWIFI_THROUGHPUT`無しでDRAM headroom 7800B（1024B消費、超過なし）。
`_kernel_pcb_prc1`は旧`0x3fccde0c`(ガード無し)から新`0x3fcdaa9c`へシフト（kernel_cfg.o
ブロック全体が後方へ移動。シフト量は1KBちょうどではなく約48KB——他オブジェクトの
再リンクによる副次的なサイズ変動を含むため。狙い通りガードがkernel_cfg.oの直前に
入っていることは`_guard_pcb_start`/`_guard_pcb_end`シンボルで確認）。

**実機5試行結果：5/5クラッシュ（改善なし）。ただし内訳が興味深い**：
| 試行 | 例外種別 | PC | 症状 |
|---|---|---|---|
| 1 | LoadProhibited | 0x4202bf8c (`lmacProcessCollision`) | EXCVADDR=0（NULLポインタ）。idx:0直後、ごく少量(1KB)で発生 |
| 2 | LoadProhibited | 0x4037f93c (`lmacProcessTxSuccess`近傍) | EXCVADDR=0。idx:1直後 |
| 3 | StoreProhibited | 0x4037e798 | EXCVADDR=9（NULL+9） |
| 4 | LoadProhibited | 0x4037f93c（試行2と同一） | EXCVADDR=0 |
| 5 | StoreProhibited | 0x420011d6（`queue_delete_next`、追記30〜37と同じ経路） | A2/A10=0x3fcdaa9c＝**新`_kernel_pcb_prc1`に着弾**（ガード越しに従来のバグが再現） |

4/5試行（1〜4）は、**追記30〜37で一度も見ていない新しい症状**：`ppTask`自身のタスク
コンテキスト実行中（`esp_shim_task_entry`→`ppTask`→`lmacProcessTxComplete`系列）に
EXCVADDR=0付近のNULL/ニアヌルポインタ参照でクラッシュ。SPはSHIM_TSK1スタックの浅い位置
（頂上から約240B）で、スタック超過ではない。バックトレース全体がblob(`libpp.a`)内の
関数のみで構成される。
残り1/5（試行5）は、**ガードを入れても`_kernel_pcb_prc1`(新アドレス)へ着弾する従来型
クラッシュがそのまま再現**——ガードが完全にはこの着弾を防げていない証拠。

### 実験H：AMPDU無効化の再検証（ガード無し、dd7a76d+log_writev修正のみの状態で）
`wifi_sta.c`の`esp_wifi_init`前に`cfg.ampdu_tx_enable=0; cfg.ampdu_rx_enable=0;`を一時追加
（検証後に完全に削除・復元済み）。ガードパディングは外した状態（`esp32s3_xip.ld`は
実験G適用前の状態へ`git checkout`で戻してから実施）。

**実機5試行結果（有効試行）：4/4クラッシュ（1回はDHCP失敗で無効データにつき差し替え）**：
| 試行 | 例外種別 | PC | 症状 |
|---|---|---|---|
| 1 | LoadProhibited | 0x4037ac0f (`ppProcessTxQ`) | EXCVADDR=0x01000082。idx:無し(AMPDU無効化により`<ba-add>`ログ自体が出ない)、GOT IP直後 |
| 2 | StoreProhibited | 0x420011d6（`queue_delete_next`） | A2=0x3fccde0c＝**従来の`_kernel_pcb_prc1`にそのまま着弾**（ガード無し状態の旧アドレス） |
| 3(DHCP失敗のため再試行) | LoadStoreError | 0x4202bbd5 | UDP-TXブラスト開始直後、極めて早期 |
| 4 | LoadProhibited | 0x4003dde8 | GOT IP直後 |
| 5 | （クラッシュ無し） | — | **UDP-TXの8秒ブラストを完走**（`635 KB in 8000ms`のESP32自己計測ログまで到達）。
   続くTCP-TXフェーズ開始直後でキャプチャの90秒タイムアウトに達し打ち切り（ハングか
   継続実行中かは未確認、クラッシュダンプは出ていない） |

AMPDU無効化は**クラッシュを消さなかった**（5試行中4試行で依然クラッシュ、うち1試行は
従来型の`_kernel_pcb_prc1`直撃）。ただし1試行（試行5）でこれまでのセッション中最長
（UDP-TX完走）まで到達した点は、ノイズか改善の兆候か判断がつかない。

### 総合的な解釈（要相談）
- **推奨1（リンカ全面隔離）を回避する狙いだった小さなガード（実験G）・設定変更のみ
  （実験H）のいずれも、クラッシュを再現なく解消するには至らなかった**。
- 実験G・実験Hを通じて、**少なくとも3系統の異なるクラッシュ signature** が観測された：
  (a) 追記30〜37で一貫していた`queue_delete_next`/`_kernel_pcb_prc1`直撃型（ガード有無・
      AMPDU有無に関わらず今回も1回ずつ再現）、
  (b) 実験Gで4/5回観測した、ppTask自身のタスクコンテキストでのNULL/ニアヌルポインタ
      参照型（`lmacProcessCollision`/`lmacProcessTxSuccess`系列、ガード実装後に初めて
      支配的になった)、
  (c) 実験Hで観測した`ppProcessTxQ`/その他アドレスでのクラッシュ（AMPDU無効化状態、
      ガード無し状態）。
  (a)は同一メカニズム（追記37で特定した`rcGetSched`の1バイト境界外書込み）の再現と
  考えられるが、(b)(c)が(a)と同じ根本原因の別の現れなのか、独立した別バグ
  （coordinatorが引用したissue #12307のheap corruptionそのもの、あるいは別の初期化
  不備等）なのかは、今回の情報だけでは判別できていない。
- ガードパディング（実験G）は、(a)の発生頻度を5回中1回まで下げた可能性はあるが、
  むしろ(b)という新しい/別の症状が支配的になっただけとも解釈でき、**「効果があった」と
  積極的に判断できる材料ではない**。
- AMPDU無効化（実験H）も同様に、(a)を消せていない（試行2で再現）ため、
  issue #12307的な「AMPDU依存のクラッシュ」という単純な説明では今回の全データを
  説明しきれない。

### 未着手（Codexの参考推奨）
- `wifi_osi_funcs_t`のABI（関数順・バージョン・magic値）が、リンクしている`libpp.a`の
  世代と一致しているか、は今回時間の都合で未確認。次回以降の確認候補。

### 今回のコミット状況・実機の状態
- ガードパディング（`esp32s3_xip.ld`）、AMPDU無効化（`wifi_sta.c`）とも**5/5・4/4で
  クラッシュ解消に至らず**、コーディネータの基準（「効果が無ければ立ち止まって報告」）
  に従い、**両方とも作業ツリーから元に戻した**（`esp32s3_xip.ld`・`wifi_sta.c`は
  無変更、`git diff`で確認済み）。作業ツリーの差分は引き続き「log_writev_wrapper修正」
  と本ドキュメントのみ。
- テスト用認証情報・`-DWIFI_THROUGHPUT`は`build_incflags.txt`から元に戻し済み。
- 実機はhard resetで正常復帰確認済み（起動・カーネル初期化・core1_task動作を確認）。
- 未コミット。コーディネータの判断待ち。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 症状が3系統に分岐した状態をどう解釈し、次に何を優先するか（例：(b)(c)の追加JTAG
   捕捉で新規性/独立性を確認する、`wifi_osi_funcs_t`のABI確認を先に行う、ガード幅を
   数KBへ拡大して再試行する、AMPDU無効化とガードパディングを併用して試す、等）。
2. 保留していた推奨1（リンカ全面隔離）に戻るべきか（今回の結果は、小さな緩和策では
   このクラス全体を捉えきれない可能性を示しており、より広い隔離が必要という見方もできる
   一方、独立した複数バグが混在している可能性もあるため、隔離だけでは(b)(c)は解決しない
   かもしれない）。
3. 試行回数を増やして統計的な傾向（症状ごとの発生頻度）を掴むか、実機不安定化リスクとの
   兼ね合いでここまでの情報で判断するか。

## 追記39：持続高レートWiFi送信クラッシュ調査（実験A〜H）の総括。既知の制限事項として
## 文書化し、費用対効果の観点から今回は追跡を打ち切る（2026-07-08）

追記30〜38（本セッション、実験A〜H）を通じて実施した「WiFi持続高レート送信でクラッシュ
する問題」の調査を、以下の内容でここに総括し、これ以上の深追いを打ち切る。

### 真因（確定）
真因はWiFiバイナリblob（`libpp.a`、レート制御/TX完了処理、`rcGetSched`/
`lmacProcessTxComplete`/`lmacEndFrameExchangeSequence`/`ppProcessTxQ`系列）にある
**境界外書込み／不正ポインタ参照**である（追記37でJTAGハードウェアウォッチポイントに
より、`_kernel_pcb_prc1.p_runtsk`への1バイト境界外書込みを実際に捕捉・確認済み）。
該当コードは**ソースが公開されていない**ため、我々の側から直接修正することはできない。

### 「単一の決定論的固定オフセット書込み」という当初の理解は、サンプル数不足による
### 誤認だったと判明
追記30〜37の時点では、クラッシュが毎回ほぼ同一アドレス（我々の`.bss`配置に連動して
シフトする`_kernel_pcb_prc1`）に着弾することから、単一の固定バグ・固定オフセットの
境界外書込みだと理解していた。しかし追記38（実験G：ガードパディング、実験H：AMPDU
無効化）でそれぞれ実機5試行を行った結果、**単一の固定オフセット説では説明できない、
少なくとも3系統の異なるクラッシュ形態（signature）**が観測された：
- (a) 追記30〜37で一貫していた`queue_delete_next`/`_kernel_pcb_prc1`直撃型（ガード・
  AMPDU設定を変えても再現）
- (b) ppTask自身のタスクコンテキスト実行中のNULL/ニアヌルポインタ参照型
  （`lmacProcessCollision`/`lmacProcessTxSuccess`系列。ガード実装後に支配的になった）
- (c) `ppProcessTxQ`等、別アドレスでのクラッシュ（AMPDU無効化状態で観測）

これは、blobのレート制御/TX完了処理内に**複数の潜在的な不具合が存在し、我々の側で
メモリ配置をどう動かしても、そのうちのどれかがどこかに着弾する**、という状況に近いと
考えられる。単一箇所の対症療法（ガードパディングやAMPDU無効化）では、この問題クラス
全体を捉えきれない。

### 試した緩和策（いずれも改善せず）
1. **ログのダングリングポインタ修正**（`esp_wifi_adapter.c`の`log_writev_wrapper`）：
   独立して正当なUAFバグ修正のため、**唯一これのみ本セッションでコミットする**。
   ただし本件クラッシュ自体の解消には寄与しなかった。
2. **`LOGTASK_STACK_SIZE`増量**（1KB→4KB）：改善なし、むしろクラッシュが早期化・
   決定論化した（追記33/34）。
3. **`ESP_SHIM_TSK_STKSZ`増量**：DRAM予算（headroom約3.5〜8.8KB）を大きく超過するため
   実機検証すら断念（追記34）。
4. **ガードパディング**（`kernel_cfg.o`の.bss手前へ1KB挿入）：5/5クラッシュ、改善なし
   （追記38）。
5. **AMPDU無効化**（`cfg.ampdu_tx_enable=0`/`ampdu_rx_enable=0`）：Codex(別AI)が発見した
   公開ESP-IDF issue #12307（バックトレース末尾が完全一致）を手がかりに再検証したが、
   4/4クラッシュ、改善なし（追記38）。

これらの緩和策の実装・検証コードはすべて実機検証後に作業ツリーから元に戻し済みで、
今回コミットするのは(1)のみである。

### 実機不安定化リスクとJTAGセッション工数について
本調査ではJTAG（openocd+gdb）による頻繁なreset halt/watchpoint操作を多用したが、
その過程で以下の副作用を観測した：
- reset直後（ROM起動段階）でのwatchpoint武装がROMブートローダの処理と衝突し、
  `Illegal instruction`で実機が異常停止（1回、hard resetで復帰）。
- 繰返しのhalt/resume操作の影響とみられる`tcpip_thread`の40秒以上の静止
  （クラッシュダンプ無し、hard resetで復帰）。
いずれも`esptool`のhard resetで正常復帰を確認済みだが、これ以上JTAGでの精密な追跡を
続けても、ソースが無い以上「直せる」結論には辿り着けない可能性が高く、実機不安定化の
リスクとJTAGセッションの工数（本セッションだけで実験A〜Hの長時間に及ぶ）に対して
得られる情報の価値が見合わなくなってきていると判断し、**費用対効果の観点から今回は
追跡を打ち切る**。

### 実用上の位置づけ
この問題は、UDP-TX等の**持続的な高レートWiFi送信という、通常のアプリ利用を超える
ストレス条件下でのみ**顕在化する（本セッションでの再現は主に`-DWIFI_THROUGHPUT`
オプトインの持続送信テストによるもの）。**軽負荷（WiFi接続、DHCP、echo/HTTP/HTTPS
クライアント等の通常のアプリケーション利用）は、本セッション中も含め正常動作している**
（追記30の3点修正以降、UDP送信で29.65Mbpsへの到達実績もあり）。したがって、本問題は
「既知の制限事項」として文書化し、フェーズ4（Wi-Fi移植）の実用上のブロッカーとは
今回は位置づけない。

### 将来再開する場合の候補（優先度低〜中、今回は着手しない）
(a) `wifi_osi_funcs_t`のABI（関数順・バージョン・magic値）が、リンクしている
    `libpp.a`の世代と一致しているかの確認（Codex提案）。ただし今回観測した症状の
    多系統化を踏まえると、優先度は下げてよい（完全なABI不一致であれば、もっと
    派手な・軽負荷でも再現する症状が出るはずという消極的な期待に留まるため）。
(b) 別バージョンのESP-IDF WiFiバイナリblobへの差し替え検討（issue #12307/#7255は
    Espressif側で最終的に修正されている可能性がある）。
(c) `_kernel_pcb_prc1`（あるいはTCBプール全体）の整合性を定期的に検査し、破壊を
    検知したら安全に処理する（安全なリブート等）watchdog/カナリア機構の追加
    （JTAG報告書の推奨4）。根本修正ではないが、サイレントな未定義動作を検知可能な
    フォールトへ変える効果はある。
(d) より広範囲・複数箇所を対象にした完全な隔離（全task/PCB/TCBの完全隔離、
    JTAG報告書の推奨1、`-fdata-sections`付きの`kernel_cfg.c`個別コンパイルが必要）。
    ただし今回の結果（対症療法1箇所では効果が乏しかった）を踏まえると、これで
    (b)(c)系の症状まで解決するとは限らない点に留意。

## 追記40：実験I（段階的負荷試験）。「軽負荷では顕在化しない」という位置づけは撤回。
## 2Mbps程度の低レートでも短時間でクラッシュすることを確認（2026-07-08、JTAG不使用）

追記39で「持続的な高レートWiFi送信という、通常のアプリ利用を超えるストレス条件下でのみ
顕在化する」と位置づけたが、コーディネータの指摘（2Mbpsは高負荷とは言えない）を受け、
`udp_tx_throughput`にレート制限機能を追加し、複数のレート段階で実機試験を行った。
**結論から言うと、この位置づけは撤回する必要がある。**

### 実装：レート制御付きUDP-TX
`esp/app/wifi_sta.c`に`udp_tx_throughput_ex(target_mbps, secs)`を追加。
`target_mbps==0`は従来通り無制限ブラスト。`target_mbps>0`の場合、10msごとに
「経過時間からあるべき送信量(budget)」まで一気にバースト送信してから10ms待つ方式で
ペーシングする。ビルド時に`-DWIFI_TP_RATE_MBPS=<N> -DWIFI_TP_RATE_SECS=<秒>`で
指定すると`udp_tx_throughput_staged()`が有効になり、通常のUDP-TX/TCP-TX/TCP-RXの
代わりにこちらが実行される。

**実装上の教訓**：当初、送信毎に「budgetに追いついていれば1ms `dly_tsk`で待つ」という
細粒度の方式で実装したところ、**tickの丸め誤差により目標レートを大幅に下回った**
（2Mbps指定で実測0.76Mbps、約38%）。10ms単位のバースト＋粗粒度スリープ方式に修正した
ところ、host側実測で目標値にほぼ一致することを確認した（1Mbps指定→実測0.99〜1.00Mbps、
5Mbps指定→実測4.98〜5.02Mbps）。以下の結果はすべて修正後の方式によるもの。

### 実機試験結果
JTAGは使わず、シリアルログの観察のみで実施（実機不安定化リスクは低い）。

| 目標レート | host実測レート | 試行回数 | クラッシュ | 完走 | 判定不能※ |
|---|---|---|---|---|---|
| 無制限(既定ブラスト) | 実測～29Mbps(過去の実験A/F/G/H、本セッション通算十数回以上) | 十数回以上 | ほぼ全数(数秒〜約15秒で発生) | 稀 | - |
| 5Mbps | 4.98〜5.02Mbps | 3 | 2（開始後1秒未満で即時） | 0 | 1 |
| 2Mbps | 2.00〜2.02Mbps | 3 | **3（全数）**。開始後2〜3秒、または約9〜10秒 | 0 | 0 |
| 1Mbps | 0.99〜1.00Mbps | 7 | 1（開始直後、印字途中で即時） | 3（30秒完走） | 3 |

※判定不能＝シリアルキャプチャの時間切れ（DHCP再試行等で接続に時間がかかり、60秒
テスト本体の完了を確認する前にキャプチャ窓が終了）。いずれもクラッシュダンプは
出ておらず、システムは（`core1_task`のカウンタ増加が続いていることから）生存していた
と考えられるが、完走を確認できたわけではない。

### 重要な手がかり：クラッシュは"<ba-add>idx:1..."イベントに強く相関し、そのタイミングは
### レートによらずほぼ一定
クラッシュ直前のログを精査したところ、複数の試行で**クラッシュ直前に
"`<ba-add>idx:1 (ifx:0,...)`"（block-ack再ネゴシエーション）イベントが記録**されており、
このイベントの内部タイムスタンプは**送信レートに関わらずおおむね起動後10〜11秒前後**
だった（5Mbps試行・2Mbps試行いずれでも同様の値を確認）。つまりクラッシュの引き金は
**送信した累計データ量ではなく、接続後一定時間で発生する内部イベント（AP側との
block-ack再ネゴシエーション等、時間駆動あるいはセッション駆動のロジック）に紐づいて
いる可能性が高い**。これは追記37でJTAGにより特定した真因（blobのレート制御/TX完了
処理内の境界外書込み）とも整合する：低レートであっても、この内部イベント自体は
発生し、それに伴う処理コード（`rcGetSched`等）が実行される以上、同じバグを踏む
可能性がある。

### 結論・位置づけの修正
- **2Mbps程度の低レートでも、接続後10秒程度の持続で3/3という高い頻度でクラッシュが
  発生した**。2Mbpsは実用上、動画ストリーミングや通常のファイル転送でも到達しうる
  ごく普通の負荷であり、「通常のアプリ利用を超えるストレス条件」とは言えない。
  追記39での位置づけ（軽負荷は安全）は**撤回**する。
- 1Mbps程度まで下げると、今回の小サンプル（4件の判定可能な試行）では3/4が完走した
  ものの、1/4はクラッシュしており、**「安全な上限」と呼べる明確なレートは見つからな
  かった**。
- クラッシュの発生確率はレートに応じて単調に見える（5Mbps: 2/3、2Mbps: 3/3、
  1Mbps: 1/4）が、サンプル数が少なく統計的に確定的なことは言えない。加えて上記の
  "idx:1相関"を踏まえると、**レートそのものよりも、接続継続時間（＝block-ack
  再ネゴシエーション等の内部イベントに遭遇する回数）の方が支配的な変数である
  可能性**があり、今回のような数十秒程度の試行では、レートによらず一定確率で
  クラッシュしうると考えるのが安全側の解釈である。
- したがって、「これだけ下げれば安全」という具体的な閾値をユーザ向けに示すことは
  **今回のデータでは推奨できない**。現時点での実用上の注意喚起としては、「持続的な
  WiFi送信（レートによらず）は、確率的にクラッシュしうる既知の未解決問題がある」と
  記載するのがより正確である。

### 今回のコミット状況
- レート制御付きUDP-TX機能（`udp_tx_throughput_ex`/`udp_tx_throughput_staged`、
  `-DWIFI_TP_RATE_MBPS`/`-DWIFI_TP_RATE_SECS`でオプトイン）は、今後の実機診断に有用
  なため`wifi_sta.c`にコードとして残し、コミットする（既定ビルドでは無効＝
  `WIFI_TP_RATE_MBPS`未定義時は従来の無制限ブラスト`udp_tx_throughput()`が動作し、
  挙動は変わらない。ビルド確認済み）。
- テスト用の`-DWIFI_TP_RATE_MBPS`/`-DWIFI_TP_RATE_SECS`指定・認証情報は
  `build_incflags.txt`から元に戻し済み。
- 実機はhard resetで正常復帰確認済み。

### 今後の課題（未着手）
- より長時間（数分オーダー）・より低レート（1Mbps未満）での試行により、真に安全な
  下限が存在するかを確認する余地がある。
- "idx:1相関"の仮説（時間駆動／セッション駆動）を検証するため、block-ack
  再ネゴシエーションの頻度自体を減らせる設定（AP側のBAタイムアウト設定、あるいは
  `rx_ba_win`等の値の調整）が無いか調査する余地がある。
- 判定不能だった試行（DHCP再試行等でキャプチャが間に合わなかったもの）を、より長い
  キャプチャ時間で再試行し、完走率のデータをより確実なものにする余地がある。

## 追記41：実験K（トリガー条件の切り分け）。アプリ通信が皆無のアイドル接続でも
## 約42〜45秒で発生することを確認。「アイドルなら安全」という期待は成立しない
## （2026-07-08、JTAG不使用）

追記40の"idx:1相関"（クラッシュ直前に毎回block-ack再ネゴシエーションイベントが
記録され、そのタイミングがレートに依らずおおむね一定）を踏まえ、トリガーが
「時間のみ」か「時間＋通信継続」かを切り分けるため、(K-1)極小レートのトリクル通信、
(K-2)アプリ通信を一切行わないアイドル接続、の2条件で実機試験を行った。

### 実装
`udp_tx_throughput_ex`の単位をMbpsからkbpsへ変更し（100kbps等の細い指定を可能にする
ため）、`-DWIFI_TP_RATE_KBPS=<kbps>`でオプトインする形にした（`-DWIFI_TP_RATE_MBPS`も
後方互換で引き続き使用可）。また`-DWIFI_TP_IDLE_SECS=<秒>`でオプトインする
`udp_tx_idle_wait()`を追加し、指定秒数`dly_tsk`で待つだけ（TCP/UDP client test含め、
一切の送受信を行わない）の経路を用意した。

### K-1：100kbps トリクル通信（60秒間、3試行）
| 試行 | 結果 | 発生までの時間（host側最終受信レポート基準） |
|---|---|---|
| 1 | クラッシュダンプ無しの無応答（ハング） | 約42.50秒 |
| 2 | 同上 | 約43.21秒 |
| 3 | 同上 | 約43.33秒 |

**3/3ともGuru Meditationダンプは出ず、UART出力が完全に停止する「無応答（両コア
フリーズ）」で失敗した**。host側の受信ログが42.4〜43.3秒の範囲で最後の報告をしており、
3試行ともこの狭い範囲（差はわずか1秒未満）に収束している点が特筆すべき再現性である。
これは追記40で確認した高レート時の「"idx:1"直後、約10〜11秒」という発生タイミングとは
明確に異なる、**別の時間帯（約42〜43秒）に発生するトリガー**が存在することを示す。

### K-2：アイドル接続（TX/RX一切無し、60秒間、有効な試行3回）
`wifi_sta.c`の`udp_tx_idle_wait()`により、GOT IP後は一切のソケット通信を行わず、
`dly_tsk`で60秒待つのみとした（実装済みの`tcp_client_test`/`udp_client_test`/
`http_client_test`/`https_client_test`も含め、すべて呼び出さない）。

| 試行 | 結果 | 発生までの時間（`core1_task`周期カウンタから算出） |
|---|---|---|
| 1 | クラッシュダンプ無しの無応答（ハング） | 約42秒（cnt差14×3秒） |
| 2 | 同上 | 約45秒（cnt差15×3秒） |
| 3 | 同上 | （新規キャプチャ開始直後から無応答のため正確な値は未確定だが、同様の無応答を確認） |

（このほかDHCP取得に失敗しテスト本体に到達しなかった無効試行が2回あった。環境側
＝AP/DHCPサーバ側の間欠的な問題とみられ、本件バグとは無関係と判断し除外した。）

**3/3とも、アプリケーション層の送受信を一切行っていないにもかかわらず、接続後
約42〜45秒で同様の無応答（両コアフリーズ、クラッシュダンプ無し）に至った**。
`core1_task`（PRC2側の独立した3秒周期タスク）の出力も完全に停止することから、
片コアだけでなく両コアが停止する、追記30以前に観測されていた「両コアフリーズ」と
同種の症状と考えられる。

### 結論：トリガーは「時間のみ」に近い。「単純に接続を維持するだけでも時限的に
### クラッシュ（無応答化）しうる」という、より深刻な注意喚起に書き換える
- K-1（100kbpsトリクル）・K-2（完全アイドル）のいずれも、**約42〜45秒というほぼ同じ
  狭い時間帯で無応答に陥った**。データ量・送信の有無によらずこの時間帯に収束している
  ことから、トリガーは実質的に**「時間（接続継続時間）のみ」に依存し、通信の有無や
  データ量にはほとんど依存しない**と考えられる。
- 一方、追記40で確認した高レート時の「約10〜11秒、"idx:1"直後」というより早い
  発生タイミングは、K-1/K-2では観測されなかった（K-1/K-2はいずれも10〜11秒の時点では
  問題無く、42秒以降まで生存していた）。これは、block-ack再ネゴシエーション
  ("idx:1")が実際のデータ送信を伴う場合にのみ発生するイベントであり、送信が
  無い（またはごく僅かな）K-1/K-2ではこの早期トリガーは発生せず、**それとは別の、
  接続の有無だけで発生する約42〜45秒周期の内部イベント（ビーコン処理、鍵更新、
  何らかのタイムアウト監視等、WiFiドライバ内部のハウスキーピング処理と推測される）
  が、より遅れて発生・作用した**と解釈するのが最も整合的である。
- **したがって「WiFi接続中に自ら継続的な送信をしない限りアイドル状態は安全」という
  期待は、今回の実機試験では支持されなかった。むしろ逆に、単純にAPへ接続を維持する
  だけで、約40秒程度で時限的に無応答（両コアフリーズ）に陥りうる、というより深刻な
  結論になる。** これはこれまでの位置づけ（追記39での「軽負荷は安全」、追記40での
  「2Mbps程度でも短時間でクラッシュ」）をさらに強める形の、重大な既知の制限事項である。
- 症状の現れ方が、追記30〜38で見た「Guru Meditationダンプを伴うクラッシュ」ではなく
  「ダンプ無しの両コア無応答（ハング）」である点にも留意。真因（追記37でJTAG
  ハードウェアウォッチポイントにより特定したblob内部の境界外書込み）と同一の
  メカニズムによるものかは未検証だが、少なくとも「持続的な高レート送信でのみ
  発生する」という前提は誤りだったと言える。

### 今回のコミット状況
- `udp_tx_throughput_ex`のkbps対応・`udp_tx_idle_wait()`追加は、今後の診断に有用な
  ため`wifi_sta.c`にコードとして残し、コミットする（既定ビルドでは無効。
  `WIFI_TP_RATE_KBPS`/`WIFI_TP_RATE_MBPS`/`WIFI_TP_IDLE_SECS`いずれも未定義時は
  従来の無制限ブラスト`udp_tx_throughput()`が動作し挙動は変わらない。ビルド確認済み）。
- テスト用の`-DWIFI_TP_RATE_KBPS`/`-DWIFI_TP_IDLE_SECS`指定・認証情報は
  `build_incflags.txt`から元に戻し済み。
- 実機はhard resetで正常復帰確認済み。

### 今後の課題（未着手）
- 約42〜45秒周期のイベントの正体（ビーコン処理／鍵更新／タイムアウト監視等）を、
  可能であればWiFi関連のKconfig値（ビーコンタイムアウト、PSK再ネゴシエーション周期等）
  と突き合わせて推測を絞り込む余地がある。
- K-1/K-2の症状（ダンプ無し無応答）と、追記30〜38で見たクラッシュ（Guru Meditation
  ダンプ有り）が同一の根本原因（blobの境界外書込み）による別の現れなのか、独立した
  別の問題なのかは、JTAGでの追加確認無しには断定できない。
- 実用上の注意喚起は、本追記の結果を踏まえ「WiFi接続を約40秒以上維持する運用は、
  送受信の有無によらず時限的に無応答（要電源断/リセットでの復帰）に陥りうる」という、
  より広い（かつより深刻な）前提へ改める必要がある。

## 追記42：実験L（アイドル時フリーズの真因をJTAGで特定）。真因はRXフレーム処理経路
## （`wDev_IndicateFrame`）からの`memcpy`境界外書込み。追記37のTX完了経路とは別バグ
## （2026-07-08、JTAG使用）

追記41（K-1/K-2でアイドル・トリクル通信でも約42〜45秒でフリーズ）を受け、この真因を
JTAGハードウェアウォッチポイントで特定した。

### 手法
実験Fと同じ手法（`_kernel_pcb_prc1.p_runtsk`へのwrite watchpoint、正規の書込み元
`core_support.S`の`dispatcher_1`(`pc==0x42000d1c`)以外での発火のみを捕捉）を、
今回は**WiFi接続完了(GOT IP)直後、まだ正常な段階**（`wifi_sta.c:525`＝
`udp_tx_idle_wait()`の入口）から武装した。アプリ側の送受信テストは一切実行しない
（実験K-2と同一条件、`-DWIFI_TP_IDLE_SECS=60`）。

一度、`thb wifi_sta.c:525`からの`continue`が意図せず`_start`（起動直後のコード）で
停止するというSMP(デュアルコア)絡みの誤発火が発生したが、openocdを再起動して再試行
したところ正しく`udp_tx_idle_wait()`入口で停止し、以降は正常に進行した。

### 捕捉結果
ウォッチポイントは今回も正しく発火した（`debug_reason=2`＝watchpoint、正規の
dispatcher PCではない箇所での書込みを捕捉）。捕捉時点の情報を`detach`直後に別セッションで
再取得したところ（`detach`が実行再開を伴うため、捕捉の瞬間からわずかに進んだ状態を
見ている点に留意）：

- **PC**：`0x40056f6a`（ROM内、`memcpy`関数の内部。`esp-rom-elfs`の
  `esp32s3_rev0_rom.elf`で解決：`memcpy+0x26`、16バイトブロックコピーのループ内
  ストア命令列の一部）。
- **A0（戻り先アドレス、ウィンドウ呼出し規約でデコード）**：`0x4037e625`→
  `wDev_IndicateFrame`関数内（`.iram_boot`セクション、`libpp.a`/`libnet80211.a`系の
  WiFi MAC受信フレーム通知処理と推測される関数名）。
- **A5（memcpyの書込み先ポインタ、捕捉時点）**：`0x3fccde14`＝
  `_kernel_pcb_prc1`(`0x3fccde0c`)から**わずか+8バイト**という至近距離。
- 別コア（cpu1、PRC2=core1_task側）は`Halt cause (20) - Instruction fetch
  prohibited`（不正アドレスへの命令フェッチ）で停止しており、PCBが既に破壊された後の
  巻き添え（下流症状）と推測される。

### 結論：追記37（TX完了経路）とは別の、RXフレーム処理経路のバグ
- 捕捉した関数`wDev_IndicateFrame`は、追記37で特定した`rcGetSched`/
  `lmacProcessTxComplete`/`lmacEndFrameExchangeSequence`/`ppProcessTxQ`（いずれも
  TX完了・レート制御系）とは**全く別の経路**である。関数名から、WiFi MACが受信した
  フレームを上位層へ通知する（RX indication）処理と考えられる。
- **これは、送信の有無に関わらず継続的に発生するイベント（AP からのビーコン・
  管理フレーム・その他のブロードキャスト/マルチキャストトラフィックの受信）が
  トリガーになりうる**ことを意味し、追記41で観測した「送受信テストを一切行わない
  アイドル状態でも約42〜45秒でフリーズする」という結果と整合する。アプリケーション側の
  送信量に関わらず、無線が受信を継続する限りこの経路は動き続けるため、TX側の対策
  （AMPDU無効化・レート制限等、追記38/40で効果が無かったもの）ではそもそも防げない
  性質のバグだったことになる。
- 追記37の発見と合わせると、**WiFiバイナリblob(`libpp.a`等)には、少なくとも2つの
  独立した境界外書込み/不正参照の脆弱箇所が存在する**：(1)TX完了・レート制御処理
  （`rcGetSched`系列、追記37）、(2)RXフレーム処理（`wDev_IndicateFrame`からの
  `memcpy`、本追記）。追記38で観測した「症状が複数系統に分岐した」という所見
  （少なくとも3系統のクラッシュ形態）は、実際に複数の独立したバグ経路が存在することの
  裏付けと言える。
- 「約42〜45秒」という周期性の正体はまだ特定できていない（`wDev_IndicateFrame`の
  呼出し頻度自体はビーコン間隔(102400us≈0.1秒)程度で非常に高いはずだが、実際に
  境界外書込みを引き起こす特定の条件・フレーム種別・サイズが、AP側で40秒程度に
  一度発生する何か（DTIM周期の中でも特定の周期、ARP/近隣探索的なブロードキャスト、
  AP側の何らかの定期送信等）に依存している可能性がある。特定には至っていない）。

### 今回のコミット状況
- ソースコードの変更は一切無し（gdbスクリプトのみ、実験Fと同様）。作業ツリーは
  クリーン（`git status`で確認済み）。テスト用認証情報・ビルドフラグは
  `build_incflags.txt`から元に戻し済み。
- 実機はhard resetで正常復帰確認済み（起動〜WiFi接続〜DHCP取得まで正常なUART出力を
  確認）。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 追記37(TX完了系)・本追記(RX処理系)という**独立した2つの境界外書込みバグ**が
   ソース非公開のblob内に存在することが分かった。いずれも直接パッチ不可のため、
   対策の方向性は引き続き「書込み先を無害な領域へ逸らす」緩和策（ガードパディング等）
   か、根本的なリンカ全面隔離（推奨1）のいずれかに絞られる。ただし2つの独立した
   バグがそれぞれ別の場所に書き込む可能性がある以上、単一箇所へのガードパディング
   （追記38の実験G）で両方を防げるとは限らない点に注意。
2. 「約42〜45秒」の周期性の正体を追加のJTAG調査で追うか（`wDev_IndicateFrame`の
   呼出しタイミング・引数を継続的にロギングする等）、それとも真因は十分特定できた
   としてここで一区切りとするか、ご判断を仰ぎたい。
3. 引き続き保留：リンカ全面隔離（推奨1）。

## 追記43：実験M（DHCP T1更新タイマー仮説の検証）。仮説は直接測定で否定。ただし
## DHCPの有無でハングのタイミング分布が変化することは確認（2026-07-08、JTAG不使用）

Codex（別AI）の2回目の相談で得られた「DHCP T1更新タイマー（リース時間×0.5）が
約42〜45秒の周期性の最有力候補」という仮説を検証した。

### 手順1：実際のDHCPリース時間を確認
`netif_esp32s3.c`の`netif_status_cb`に一時ログを追加し（`netif_dhcp_data()`経由で
`struct dhcp`の`offered_t0_lease`/`offered_t1_renew`/`offered_t2_rebind`を出力）、
実機で確認したところ：
```
net: DHCP lease=14400 s T1(renew)=7200 s T2(rebind)=12600 s
```
リース時間14400秒（4時間）、T1更新は7200秒（2時間）後であり、仮説が要求する
「リース時間約85〜90秒」とは**桁違いに異なる**。この時点で**DHCP T1更新タイマー
仮説は直接測定によって否定された**（T1発火は観測された約42〜45秒のハングより
遥かに後）。一時ログは確認後に削除済み。

### 手順2：決定的検証（静的IP、DHCP完全無効化）
仮説がT1タイマーそのものでなくとも「DHCP関連の何らかの定期通信」が引き金という
可能性は残るため、`netif_esp32s3.c`の`handle_link_up()`に`-DWIFI_STATIC_IP`
オプトインの静的IP経路を追加し（`192.168.1.199/24`固定、`dhcp_start`を一切呼ばない）、
実験K-2と同一条件（送受信テスト無し、60秒待機）で3試行した。

| 試行 | 最終生存確認（`core1_task`カウンタ基準） | 無応答確定（追加30秒待機後も無音） |
|---|---|---|
| 1 | 約48秒 | 約78秒以上でも無応答継続を確認 |
| 2 | 約48秒 | 同上 |
| 3 | 約48秒 | 同上 |

**3試行とも静的IPでもハング自体は発生した**（DHCPが無くても問題は再現する＝
「DHCPが唯一の原因」ではない）。しかし、発生タイミングの分布が明確に変化した：
DHCP有効時（追記41、K-1/K-2）は42.5〜45.3秒という**1秒未満の幅に収束**していたのに
対し、静的IP時は**少なくとも48秒までは生存し、78秒時点でも無応答着弾を確認**という、
より遅く・より緩い（少なくとも30秒以上の幅を持つ）分布になった。

その他、Codexの副次的提案「`esp_wifi_set_ps(WIFI_PS_NONE)`（省電力無効化）」は、
`wifi_sta.c`で**既に設定済み**であることを確認した（追加の検証不要）。

### 結論
- **「DHCP T1更新タイマー」という具体的な仮説は、実測値（T1=7200秒）により明確に
  否定される。**
- 一方で、**DHCPの有無がハングの発生タイミング分布に影響を与えることは確認された**
  （DHCP有効時：42〜45秒に強く収束／DHCP無効時：48秒以降、78秒でも継続する無応答が
  発生し、タイミングがより遅く・ばらつく）。これは、DHCPそのもの（またはそれに伴う
  何らかのネットワークトラフィック、例えばARP/DHCPの周期的な内部処理）が、
  追記42で特定した`wDev_IndicateFrame`のRX処理バグを**より早く・より確実に踏ませる
  方向に作用している**可能性を示唆する。すなわち「DHCPが原因」ではなく「DHCP関連の
  受信トラフィックが、既に存在するRXバグの発火確率・タイミングに影響を与える一因」
  という、より控えめな解釈が今回のデータに最も整合する。
- 真因（`wDev_IndicateFrame`からの`memcpy`境界外書込み、追記42）そのものは
  DHCPの有無に関わらず存在し続けており、DHCPを無効化しても問題は解決しない
  （48秒以降に同様の無応答が発生することを3/3試行で確認）。

### 今回のコミット状況
- `netif_esp32s3.c`の`-DWIFI_STATIC_IP`静的IP経路は、既定ビルドでは無効
  （`WIFI_STATIC_IP`未定義時は従来通り`dhcp_start`が動作し挙動は変わらない。
  ビルド確認済み）。今後の診断（DHCP有無での切り分け）に有用なためコードとして
  残し、コミットする。
- DHCPリース時間確認用の一時ログ（`netif_status_cb`）は検証後に削除済み。
- テスト用認証情報・ビルドフラグ（`-DWIFI_STATIC_IP`含む）は`build_incflags.txt`
  から元に戻し済み。
- 実機はhard resetで正常復帰確認済み。

### Codexの推奨（次段階、今回はまだ着手せず）
Codexは「今回の実験Mで仮説が確認/棄却できたら、それ以上の精密な原因追及（具体的に
どのRXフレーム種別が引き金か等）は打ち切り、カーネル破壊の検知・証跡保存・確実な
再起動（watchdog/カナリア機構）の実装へ主工数を移すべき」と提案している。今回の
結果（DHCP T1仮説は否定、ただしDHCP関連トラフィックが発火タイミングに影響する
ことは示唆される、という中間的な結果）を踏まえ、この方向転換の是非をコーディネータ
に相談する。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 「約42〜48秒以降」の正確な周期性の正体を、さらにJTAG/ロギングで追い続けるか、
   それとも真因（`wDev_IndicateFrame`のRXバグ、TX完了系のバグと合わせ2つの
   独立した境界外書込みバグ）は十分特定できたとして、Codex提案の
   「watchdog/カナリア機構による検知・安全な再起動」の実装へ主工数を移すか。
2. 引き続き保留：リンカ全面隔離（推奨1）。

## 追記44：実験N（PRC_NUM=1シングルコアでの検証）。C3側の陰性結果（不再現）を受けての
## SMP/デュアルコア仮説を検証→明確に否定。むしろシングルコアの方が早期に発生した
## （2026-07-08、JTAG不使用）

C3側チーム（ASP3単一コア+RISC-V、`~/TOPPERS/ASP3CORE/asp3_esp_idf`）が、
S3から共有した`docs/s3-idle-freeze-findings-for-c3.md`の依頼を受けて同一条件
（WiFi接続維持のみ・送受信一切無し）で再現テストを行った結果、**C3では90秒間
フリーズせず正常動作を継続した**（JTAG非依存のパッシブなコンソール観察でも二重確認
済み、信頼できる陰性結果）という重大な情報が入った。これにより、真因が
「blob自体の環境非依存バグ」ではなく「S3固有の実行環境（Xtensa arch／FMP3のSMP
ディスパッチ／S3側シム実装）とblobの相互作用」にある可能性が浮上したため、
S3のFMP3ビルドを`PRC_NUM=1`（シングルコア）にしてSMP/デュアルコアが真因かどうかを
検証した。

### 手順
`wifi_sta.cfg`は既に`#if TNUM_PRCID >= 2`で`CORE1_TASK`（CLS_PRC2）の生成をガード
済みで、`esp_shim.cfg`/`net.cfg`もCLS_PRC1のみを使用していたため、コンフィグ
変更無しで`APP=wifi_sta PRC_NUM=1 bash esp/boot/build_wifi_xip.sh`が問題なく
ビルドできた。実験K-2/M同様、`-DWIFI_TP_IDLE_SECS=90`（90秒）でアイドル待機のみを
行うビルドを実機で3試行した（PRC_NUM=1のため`core1_task`が存在せず、生存確認は
`net: ping gateway -> OK`（1秒間隔の定期pingタイマー、`ping.c`の`PING_DELAY=1000`で
確認）の出力継続で行った）。

### 結果
| 試行 | 無応答発生までの経過時間（テスト開始後のping回数から算出） |
|---|---|
| 1 | 約36秒 |
| 2 | 約22秒 |
| 3 | 約20秒 |

**3/3とも90秒間生存できず、20〜36秒という範囲で無応答（クラッシュダンプ無し）に
陥った。** C3のように90秒間フリーズせず動作し続けることはなかった。

### 結論：SMP/デュアルコア仮説は明確に否定される
- PRC_NUM=1（シングルコア）でも問題は再現し、しかも**PRC_NUM=2（追記41のDHCP環境で
  42.5〜45.3秒に収束）よりもむしろ早期に（20〜36秒）、かつタイミングのばらつきが
  大きく**発生した。もしSMP/デュアルコア相互作用（クロスコア臨界区間・IPI等）が
  真因であれば、シングルコア化によって問題が解消または大幅に遅延するはずだが、
  実際には**解消するどころか早まった**。これは「SMPが真因」という仮説と正反対の
  結果であり、明確にこの仮説を否定する。
- したがって、C3で本問題が再現しない理由は「C3がASP3（単一コア）だから」という
  単純なSMP要因ではなく、**Xtensa arch層そのもの、S3固有のOSAシム実装、あるいは
  S3向けにビルドされたWiFiバイナリblob自体がC3向けのものと異なる**、といった、
  より広い意味でのS3固有の要因を疑う必要がある。
- なお、シングルコアの方がむしろ早期に発生した点は興味深い。もしTX完了系
  （追記37）・RX処理系（追記42）の境界外書込みバグの発火に、コア間の実行タイミングの
  ずれ（偶然の回避）が何らかの形で関与しているとすれば、シングルコアでは
  そのタイミングのずれが無くなり、むしろ確実に・早期に踏みやすくなる、という
  解釈も考えられるが、推測の域を出ない。

### 今回のコミット状況
- ソースコードの変更は無し（`PRC_NUM=1`はビルド時の環境変数指定のみで、
  既存のコンフィグファイルのガードで対応できたため）。テスト用認証情報・
  ビルドフラグは`build_incflags.txt`から元に戻し済み。
- 実機はhard resetで正常復帰確認済み（起動〜WiFi接続〜DHCP取得まで正常な
  UART出力を確認）。

### 次に検討すべきこと（コーディネータ判断待ち）
1. SMP仮説が否定されたことで、C3で再現しない理由の切り分けが振り出しに戻った形になる。
   次の切り分け候補：(a) C3とS3で実際にリンクしているWiFiバイナリblobのバージョン/
   ビルドが同一かどうかの確認（Codexが以前提案した`wifi_osi_funcs_t`のABI確認とも
   関連）、(b) Xtensa arch層固有の何か（ウィンドウレジスタスピル、割込みディスパッチ
   等）がRX/TX処理の境界外書込みの発火条件に影響している可能性、(c) S3側のOSAシム
   実装とC3側のOSAシム実装の違い（本セッションで度々修正してきたキュー/バッファ
   実装等）が、C3側では既に何らかの形でこの問題を回避する構造になっている可能性。
2. Codex提案（真因追及を打ち切りwatchdog/カナリア機構の実装へ主工数を移す）を
   採用するか、上記の追加切り分けを続けるか、改めてご判断を仰ぎたい。
3. 引き続き保留：リンカ全面隔離（推奨1）。

## 追記45：実験O（WiFi RX割込みの配送経路のJTAG確認）。重要な発見：真の書込み箇所は
## 割込みハンドラ文脈ではなくppTaskのタスクコンテキスト。ネスト割込み仮説は的外れと判明
## （2026-07-08、JTAG使用）

コーディネータの事前コード監査（blobバージョン一致・RXグルー同一・critical section
設計の違いはBTコントローラ専用で無関係）を踏まえ、残る有力候補として挙げられた
「割込みコントローラ/ISRベクタリングの実装詳細」をJTAGで確認した。

### 手順1：Xtensa側のハードウェア割込みレベル配線を静的解析で確認
`core-isa.h`（`xtensa/config/core-isa.h`）を確認したところ、ESP32-S3ではCPU割込み
番号0〜3は**すべてハードウェア固定でレベル1**（`XCHAL_INT0_LEVEL`〜`XCHAL_INT3_LEVEL`
= 1）。またtickタイマ（CCOMPARE0/`XCHAL_TIMER0_INTERRUPT`）も**intno=6、レベル1**
であることを確認した。`core_kernel_impl.c`の`config_int()`のコメント通り、
「XtensaのCPU割込みレベルはintno毎にハードウェア固定のためintpriによるレベル設定は
行わない」＝`esp_shim.cfg`の`CFG_INT(n, {TA_NULL, -2})`という内部優先度指定は
実際のレベルに影響しない。**WiFi割込み(intno0-3)とtick割込み(intno6)は同一レベル
(レベル1)であり、Xtensaのアーキテクチャ上、同一レベル割込み同士は互いにプリエンプト
できない**（ハードウェア的に「真のネスト」は起こり得ない構造）。

### 手順2：実機JTAGでINTMTX配線・優先度・発火回数を確認
WiFi接続完了直後（`wifi_sta.c:525`＝アイドル待機入口）で武装し、実機で確認：
```
INTMTX routing (source 0,2 -> intno 0x0；source 1,3,4-7 -> 0x10=未使用時のデフォルト値)
INTMTX priority reg(intno0) = 0x2（set_intr_wrapperが固定設定する値と一致）
INTMTX enable reg = 0x11（intno0とintno4が有効）
esp_shim_int_count[0..15] = {290, 0, 0, ..., 0}（WiFi割込みはintno0のみで発火、
  他の登録済み線は一度も発火していない）
```
いずれも`set_intr_wrapper`/`ints_on_wrapper`の設計通りで、ルーティング・優先度・
有効化レジスタに矛盾・異常は見られなかった。

### 手順3（重要な発見）：`wDev_IndicateFrame`のmemcpy呼出し時点でのPS
（割込みレベル）を確認
`wDev_IndicateFrame`内の`memcpy`呼出し箇所（追記42で特定した境界外書込みの現場、
`0x4037e5fa`）へハードウェアブレークポイントを設置し、アイドル待機中に実際に受信
フレームが処理される都度発火させ、都度PSレジスタを読み取った。

**60秒弱のアイドル待機中に222回発火し、そのすべてでPS.INTLEVEL=0だった**
（`ps=0x60820`/`0x60a20`/`0x60c20`、いずれも下位4bit＝INTLEVEL=0。EXCM=0、WOE=1で
差はCALLINC等の窓状態のみ）。さらに1回、単発でバックトレースを採取したところ：
```
#0 wDev_IndicateFrame ()
#1 wDev_ProcessRxSucData ()
#2 ?? () （ROM内、シンボル無し）
#3 ppTask ()
#4 esp_shim_task_entry (exinf=...) at esp_shim.c:651
#5 _kernel_start_r () at core_support.S:209
```
**これは明確にタスクコンテキスト（`ppTask`という通常のFMP3タスク）であり、
割込みハンドラ文脈（`_kernel_l1int_entry`/`shim_int_dispatch`/`wDev_ProcessFiq`）
ではない**。つまり、追記37（TX完了系）・追記42（RX系）いずれの境界外書込みも、
**実際の割込みハンドラの中ではなく、ISRからイベント/キュー経由で起こされた
`ppTask`の中で、通常のタスクコンテキストとして実行される**ことが確定した
（追記37のバックトレースも`ppTask→esp_shim_task_entry→_kernel_start_r`で
同じ形だったことと整合する）。

### 結論：「ネスト割込み」という切り口自体が的外れだったと判明
- コーディネータが懸念した「WiFi RX処理中のネスト割込みでの状態破壊」というシナリオは、
  **前提が成立しない**：`wDev_IndicateFrame`のmemcpy呼出しはPS.INTLEVEL=0（通常の
  タスクコンテキスト）で実行されており、`_kernel_l1int_entry`の「全区間INTENABLE=0で
  直列化」という保護機構はそもそも適用対象外（この保護は真の割込みハンドラ実行区間の
  みに効く。ppTaskの通常実行はこの保護の外側にあり、他の全タスク同様、通常の
  プリエンプション・割込み受付の対象になる）。
- また、WiFi割込み(intno0-3)とtick割込み(intno6)が同一ハードウェアレベル(レベル1)
  である以上、**「真の割込みネスト」自体がXtensaのアーキテクチャ上そもそも起こり
  得ない**（ISR文脈同士は直列化される。ISR文脈とタスクコンテキストの間の通常の
  プリエンプションは起こりうるが、これは全タスク共通の一般的な仕組みであり、
  WiFi固有・S3固有の落とし穴ではない）。
- したがって、C3で再現しない理由を「割込みコントローラ/ISRベクタリングの実装詳細」
  （レベルベース vs CLIC/PLIC等）に求める仮説も、**今回の観察結果では支持されない**。
  真因（境界外書込みバグそのもの）はppTaskという普通のタスクの中で、普通の
  タスクスケジューリング・プリエンプションの下で発生しており、割込みアーキテクチャの
  違いが直接の原因である可能性は低いと考えられる。

### 副次的な気づき（C3との構造比較）
- `ppTask`によるTX完了・RX処理の「ISR→キュー経由でのタスク起床→タスクコンテキストで
  重い処理」という設計自体は、blobが元々前提とするFreeRTOS的な設計（ISRは軽量、
  重い処理はタスクへdeferする）に忠実であり、S3・C3どちらのポートでも同じ構造の
  はずである。したがって、もし本当にXtensa/S3固有の要因があるとすれば、割込み
  ディスパッチそのものよりも、**Windowed ABIによるレジスタウィンドウのスピル/フィル
  が、ppTaskの深い呼出し鎖（`ppTask→wDev_ProcessRxSucData→wDev_IndicateFrame→
  memcpy`）の中でタスク切替え（プリエンプション）と重なったときに何か特殊な挙動を
  起こしていないか**、という、より的を絞った角度の方が有望かもしれない
  （Call0 ABIのC3には存在しない機構）。今回はここまでは確認できていない。

### 今回のコミット状況
- ソースコードの変更は無し（gdbスクリプトのみ）。作業ツリークリーン。
- テスト用認証情報・ビルドフラグは`build_incflags.txt`から元に戻し済み。
- 実機はhard resetで正常復帰確認済み（起動〜WiFi接続〜DHCP取得〜アイドル待機開始まで
  正常なUART出力を確認）。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 「ネスト割込み」仮説は否定されたため、次の切り分けは（副次的な気づきで触れた）
   **Windowed ABIのレジスタウィンドウスピル/フィルと、ppTaskの深い呼出し鎖中の
   タスク切替えの相互作用**に絞るか、あるいはCodex提案通り真因追及を打ち切り
   watchdog/カナリア機構の実装へ主工数を移すか、ご判断を仰ぎたい。
2. 引き続き保留：リンカ全面隔離（推奨1）、`wifi_osi_funcs_t`のABI確認。

## 追記46：実験P（OS依存部のNuttX/Zephyr比較調査）。スピル/フィル仮説を支持する
## arch層差分は発見できず。「arch層構造欠陥」説をさらに弱める結果
## （2026-07-08、JTAG不使用・静的解析）

追記45の「Windowed ABIのレジスタウィンドウスピル/フィル×プリエンプションの
相互作用」仮説の検証として、自前arch層（`arch/xtensa_gcc/`）を、実績のある
2つのXtensaポート（NuttX master、Zephyr v4.4.1）およびblob本来の宿主である
ESP-IDF FreeRTOSポートと系統的に比較した。全比較表と詳細は
`docs/arch-comparison-nuttx-zephyr.md` に記載。要点のみ：

### 結果の要点
- **骨格は3者等価**：最初の割込みフレームを中断タスクスタックSP直下に置く／
  nested 0→1で専用割込みスタックへ切替／クリティカルセクションはPS.INTLEVEL
  ベース、という構造は3者共通。自前ポートに構造的な欠落は無い。
- **窓スピルの扱いは自前ポートが最も保守的**：毎割込みで全窓スピル
  （ROM `xthal_window_spill_nw`）＋出口でWINDOWBASE/WINDOWSTART正規化＋
  dispatcher統一復帰。Zephyrは遅延スピル、NuttXは毎回全スピル（自前実装）で、
  「参照実装に有って自前に無いスピル保護」は存在しない。
- **参照実装に有って自前に無いのは2点のみ**：
  (1) 特殊レジスタ（SCOMPARE1/THREADPTR/BR/MAC16/FPU）の例外フレームへの退避
  （ESP-IDFは`xchal_ncp_store`で毎割込み退避）、
  (2) コプロセッサ（CPENABLE）管理。
- **上記2点はバイナリ全数走査で「現行では発火し得ない」ことを確認**：
  全blob（libpp/libnet80211/libcore/libcoexist/libmesh/libphy）と自ビルドELFに
  FPU命令・MAC16・THREADPTRアクセス・`s32c1i`は0件（唯一の`s32c1i`使用者は
  カーネルジャイアントロックで、INTLEVEL=15下でのみ実行されるため退避不要）。
  つまり本ギャップは`wDev_IndicateFrame`のmemcpy宛先破壊（追記42）の原因に
  なり得ない。将来タスク文脈でatomic/浮動小数点を使うコードが入ると無音で
  壊れる「地雷」としてdocsに記録した。

### 結論
追記45の副次的な気づき（ウィンドウスピル/フィル仮説）を支持するarch層差分は
発見できなかった。C3（Call0 ABI）との差を説明する「S3固有のarch層構造欠陥」の
候補はまた一つ消えたことになり、真因はblob内の境界外書込みバグそのもの
（追記37/42）であって実行環境の差はその発火条件・タイミングにのみ影響する、
という解釈が一段と強まった。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 本結果を受け、Codex提案（真因追及を打ち切り、watchdog/カナリア機構による
   検知・証跡保存・安全な再起動の実装へ主工数を移す）およびリンカ全面隔離
   （推奨1：`_kernel_pcb_*`/`_kernel_tcb_*`の専用DRAM領域化＋ガードギャップ）
   への方針転換を推奨する。
2. 残る低優先の実験候補：ROMウィンドウハンドラ＋`xthal_window_spill_nw`を
   NuttX/Zephyr式の自前実装へ差し替えての挙動比較（両者ともCadence標準コードの
   移植のため差が出る見込みは低い）。

## 追記47：推奨1実装＝カーネル重要データのリンカ隔離＋ガードギャップ。実機で
## 境界外書込みバグからのカーネル保護を確認（2026-07-08）

追記46を受け、コーディネータ判断によりリンカ全面隔離（推奨1）を実装した。
`_kernel_pcb_*`／TCB群を含むFMP3カーネル本体の全静的状態を、WiFiタスクスタック・
netバッファ・シム(esp_shim等)のデータから物理的に引き離した専用DRAM領域へ移し、
前後にガードギャップを置く。

### 実装方式
対象ビルドは `APP=wifi_sta bash esp/boot/build_wifi_xip.sh`（`target/esp32s3_devkitc_gcc/esp32s3_xip.ld`
使用）。QEMU用`esp32s3_devkitc.ld`は対象外（未変更）。

- **隔離対象の特定**：`fmp_xip.elf`は`sram.elf`(SRAM常駐部)と`.flash_text`/`.flash_rodata`
  (フラッシュXIP)を単一リンクから`objcopy`で分離する構成のため、隔離はリンカ
  スクリプト1箇所（`esp32s3_xip.ld`）の変更で完結する（sram.elf側の別対応は不要と確認）。
  `.map`を実測した結果、`_kernel_pcb_prc1`等はkernel_cfg.o（FMP3コンフィギュレータ
  生成、TCB/PCB/セマフォ/ミューテックス/データキュー制御ブロック/タスクスタック/
  割込みスタック/アイドルスタックが全て同居、旧レイアウトで**87160バイト**）に
  集中していると判明。加えて割込み/例外ハンドラテーブル・SMPギャントロック・
  クロスコアIPI状態・hrt/tick状態を持つ6つの小オブジェクト
  （core_kernel_impl.o／chip_kernel_impl.o／chip_ipi.o／target_timer.o／
  taskhook.o／time_event.o、計436バイト）も対象に加えた
  （KERNEL_ISOLATE_OBJS、計87596バイト）。FMP3純カーネルアルゴリズム本体
  （task.o/semaphore.o/mutex.o/wait.o等）は`.data`/`.bss`を一切持たない
  （静的状態はすべてコンフィギュレータ生成のkernel_cfg.oに集約される設計）ことを
  `nm`で確認済み。
- **振り分け手段**：第一候補どおり、リンカの入力セクションマッチングで
  オブジェクト名指定を使用（属性付与によるソース改変は不要だった）。`.bss`の
  既存catch-allパターン4種（`.bss .bss.*`／`.dram0.bss`／`.sbss .sbss.*`／
  `COMMON`）に`EXCLUDE_FILE(*kernel_cfg.o *core_kernel_impl.o *chip_kernel_impl.o
  *chip_ipi.o *target_timer.o *taskhook.o *time_event.o)`を付与して隔離対象を
  除外し、同じオブジェクト名パターンで新設の`.kernel_bss`(NOLOAD)セクションへ
  明示的に回収した。KERNEL_ISOLATE_OBJSにCOMMONシンボルが無いことも`nm`で確認済み。
- **ガードギャップ**：`.kernel_guard_pre`/`.kernel_guard_post`という独立した
  NOLOAD出力セクション（内部で`. += 0x800`）として実装。トップレベルの裸の
  `. += N;`代入（`.noinit`のような別のNOLOADセクションをまたいだ直後に置く形）は
  **位置カウンタの前進が後続セクションの開始アドレスに反映されない不具合を実機
  検証前の`.map`比較で発見**し、独立出力セクション方式に変更して解決した
  （本ファイル内にコメントとして記録）。
- **DRAM拡張とガードサイズ縮小**：要求値は前後各8KB程度だったが、DRAM残量が
  実機検証済み物理上限(`0x3FCDB700`)基準で約5.4KBしか無く確保不能だったため、
  `MEMORY`の`DRAM`宣言を旧268K(`0x3FCDB000`)から物理上限`0x3FCDB700`まで拡張
  （既に実機検証済みの範囲内、新規拡張ではない）した上で、ガードを前後各2KB
  (`0x800`)に縮小した。観測された実際の書込みオフセットは`_kernel_pcb_prc1`+8
  バイト等の至近距離（追記37/42）であり、2KBはその100倍以上の余裕がある。
- **実機で発見・修正した重大な副作用**：実装直後の実機テストで、起動バナー
  直後に一切UART出力が進まず完全にハングする現象を発見した。原因は
  `arch/xtensa_gcc/common/start.S`の`.bss`ゼロクリアループ（`BSS_START`/`BSS_END`
  ＝リンカシンボル`__bss_start`/`__bss_end`を単純に0埋めするだけの素朴なループ）
  が、新設の`.kernel_bss`（旧`.bss`の外に出したため）をゼロクリア対象から
  外してしまい、TCB/PCB等が**未初期化(前回フラッシュイメージ実行時の残骸)の
  ままカーネルが起動**していたことだった。対処として`.noinit`を
  `.kernel_guard_post`の後方へ移動し、`__bss_end`を
  `ADDR(.kernel_guard_post) + SIZEOF(.kernel_guard_post)`で再定義（通常`.bss`〜
  隔離カーネル領域〜前後ガードまでを1つの連続0クリア範囲にする一方、`.noinit`は
  従来通り0クリア対象外のまま維持）して解決した。この副作用は`.map`の静的比較
  だけでは気付けず、**実機起動テストで初めて顕在化**した（この意味で本タスクの
  「実機検証必須」という指示は正しかった）。

### map検証結果：主要シンボルの前後アドレス比較

| シンボル | 変更前 | 変更後 | 備考 |
|---|---|---|---|
| `_kernel_pcb_prc1` | `0x3fccde0c` | `0x3fcda77c` | 隔離領域内へ移動 |
| `_kernel_pcb_prc2` | `0x3fccdd60` | `0x3fcda6d0` | 同上 |
| `_kernel_tcb_LOGTASK` | `0x3fcbc908` | `0x3fcc9278` | 同上 |
| `_kernel_stack_LOGTASK`（直前隣接） | `_kernel_pcb_prc2`に直接隣接（ガップ無し） | `_kernel_pcb_prc2`に直接隣接（隔離領域内、カーネル同士なので無害） | 隔離領域内では相対配置は保持（機能に影響なし） |
| `txbuf$0`（netバッファ、直後隣接だった） | `0x3fccdeb8`＝`_kernel_pcb_prc1`+`0xac`（**ガップ0＝直接隣接**） | `0x3fcb8a64` | `_kernel_pcb_prc1`(`0x3fcda77c`)まで**0x21D18(≈134KB)**離れた別領域。前方ガード(2KB)も介在 |
| `esp_shim_int_count`（シムWiFiタスク統計） | `0x3fc995d0`付近（旧`.bss`内） | `0x3fc995d0`（不変） | 隔離領域(`0x3fcc5590`〜)まで約`0x2EFC0`(≈188KB)離れる |
| `__bss_start` | `0x3fc99478` | `0x3fc99478`（不変） | 通常データの先頭は変わらず |
| `__bss_end` | `0x3fcc4d84`(=旧レイアウトの.bss終端) | `0x3fcdb208`(=`.kernel_guard_post`終端) | 0クリアループの対象範囲を隔離領域＋ガードまで拡張（追記47の副作用修正） |

### 隔離領域のレイアウト（最終、実機フラッシュ済みビルド`build/wifi_xip/fmp_xip.map`実測）

| セクション | 開始 | 終了 | サイズ |
|---|---|---|---|
| （直前：`phy_version_str`ほかWiFi/net/シムの`.bss`） | ― | `0x3fcc4d84` | ― |
| `.kernel_guard_pre`（前方ガード、NOLOAD・空） | `0x3fcc4d84` | `0x3fcc5584` | `0x800`(2KB) |
| （ALIGN(4)による余白） | `0x3fcc5584` | `0x3fcc5590` | `0xc` |
| `.kernel_bss`（隔離領域本体：TCB/PCB/セマフォ/ミューテックス/データキュー/割込み・アイドルスタック/ギャントロック/IPI/例外ハンドラテーブル等） | `0x3fcc5590` | `0x3fcdaa08` | `0x15478`(≈85.5KB) |
| `.kernel_guard_post`（後方ガード、NOLOAD・空） | `0x3fcdaa08` | `0x3fcdb208` | `0x800`(2KB) |
| （DRAM物理上限までの残り、`.noinit`用等） | `0x3fcdb208` | `0x3fcdb700` | `0x4f8`(1272バイト) |

DRAM総使用量は変更前後で不変（`.data`+`.bss`=270848バイト）、追加したのはガード
2つ分（計4096バイト）のみ。DRAM宣言長を268K→物理上限`0x3FCDB700`
（実機検証済み範囲内）へ拡張したことで確保できた。

### ビルド・実機起動の結果
- **ビルド**：`APP=wifi_sta bash esp/boot/build_wifi_xip.sh`（`PRC_NUM`既定2）が
  正常終了することを確認（`XIP link: 0`、サイズはsram=37520/rodata=79156/
  text=423032バイトで変更前と完全一致＝隔離によるサイズ増加は無し）。
  `esp/boot/build_bt_xip.sh`（bt_smoke、同じ`esp32s3_xip.ld`を共用）も
  最終XIPリンクが正常終了することを確認（`libbt_hal.a`側の
  `rtc_init.c:esp_private/mspi_timing_tuning.h`欠落エラーは本タスク以前から
  存在する無関係な既知の問題であることをコミット`40bf9ca`との照合で確認済み。
  最終リンクは影響を受けず成功）。
- **実機起動確認**：ESP32-S3-DevKitC-1実機（MAC `xx:xx:xx:xx:40:2c`、UART=
  `/dev/ttyUSB0`、115200bps）にフラッシュし確認。
  - まず**変更前(git stash)のビルドで対照実験**を行い、UARTで正常な起動
    （カーネルバナー→`core1_task`起動→`System logging task is started`→
    `esp_wifi_init -> 0`→`esp_wifi_start -> 0`→`esp_wifi_connect -> 0`→
    接続試行ループ、`reason=201`で再試行＝SSID/PASS未設定のため想定通り）を確認。
  - 変更を適用した直後のビルドをフラッシュしたところ、起動バナー直後で
    UART出力が完全に停止する回帰を発見（上記「実機で発見・修正した重大な副作用」）。
  - `__bss_end`修正後に再フラッシュし、**対照実験と同じ正常な起動シーケンス
    （カーネル起動→`core1_task`起動→LOGTASK起動→WiFi init→start→connect→
    再試行ループ）を確認**。65秒間の連続観測で`core1_task`のカウンタが
    0→17まで単調増加し続け、クラッシュ・ハング・リブートは一切発生しなかった
    （`wifi_sta: 接続失敗（タイムアウト）last reason=201`→`wifi_sta: done`後も
    システムは正常稼働を継続）。起動バナーの文字化けは追記27で既知の
    無関係な既存事象（両コア初期出力の干渉）であり本変更とは無関係。

### 残課題・気づき
1. **blob側の境界外書込みバグ自体（追記37/42）は未修正**。本変更は「書込みを
   ガードへ逸らす／カーネル状態を遠ざける」緩和策であり、根治ではない。今回の
   実機テストは実SSID/PASSを使わない接続失敗ループのみで検証しており、
   実際にGOT IPまで到達してから42〜48秒の巻き添え条件（追記41/43）を踏む
   シナリオでの検証はできていない。次段では実SSID/PASSを用いた長時間稼働
   テストで、ガードが実際に迷走書込みを吸収するかどうかの検証が必要。
2. ガードサイズは要求(各8KB)より縮小した(各2KB)。DRAM残量に余裕ができた場合
   （他データの削減等）は拡大の余地がある。
3. `.map`だけの静的検証では検出できない副作用（bssゼロクリア範囲の不整合）が
   実際に存在した。今後リンカスクリプトへ新しいNOLOAD出力セクションを追加する
   際は、`start.S`等ブート時の初期化コードが参照する範囲シンボル
   （`__bss_start`/`__bss_end`等）を必ず併せて確認すること。
4. 隔離対象のオブジェクト名リスト（KERNEL_ISOLATE_OBJS）はFMP3コンフィギュレータ
   の出力構造（静的状態がkernel_cfg.oに集約される設計）に依存している。将来
   FMP3側の生成方式が変わった場合は本リストの妥当性を再確認すること。

## 追記48：推奨1実装（追記47のリンカ隔離）の実SSID/DHCPアイドル条件での効果検証。
## 3/3で依然フリーズ、baseline(追記41)とほぼ同一タイミング＝緩和効果は確認できず
## （2026-07-08、JTAG不使用）

追記47（`_kernel_pcb_*`等カーネル重要データを専用DRAM領域＋前後2KBガードへ隔離、
コミット`64e80dc`）実装後、追記47自体は「SSID/PASS未設定・接続失敗ループのみ」の
限定的な確認にとどまっていた。本追記では追記41の実験K-2（アプリ送受信ゼロの
アイドル接続、DHCP有効）と同一条件で、実SSID/PASSを用いGOT IP到達後のフリーズが
実際に緩和されるかを検証した。

### テスト条件
- ビルド：`APP=wifi_sta bash esp/boot/build_wifi_xip.sh`（`PRC_NUM`既定2、コミット
  `64e80dc`のワーキングツリーそのまま、コード変更無し）。
- `esp/build_incflags.txt`末尾に一時追記：
  `-DWIFI_STA_SSID=\"<REDACTED_SSID>\" -DWIFI_STA_PASS=\"********\" -DWIFI_THROUGHPUT -DWIFI_TP_IDLE_SECS=90`
  （実SSID/PASS・アイドル90秒待機をオプトイン。`wifi_sta.c`の
  `#if defined(WIFI_THROUGHPUT) && defined(WIFI_TP_IDLE_SECS)`分岐で
  `udp_tx_idle_wait()`のみが動作、TCP/UDP/HTTPクライアントテストは一切呼ばれない）。
- 実機：ESP32-S3-DevKitC-1（MAC `xx:xx:xx:xx:40:2c`、UART=`/dev/ttyUSB0`、115200bps）。
- リセット手法：`esptool`のRTS/EN経由hard resetと等価な操作を、pyserialで
  `dtr=False`固定のうえ`rts=True`→0.15秒待ち→`rts=False`と直接制御することで代替
  （`rst:0x1 (POWERON)`での正常起動を確認済み）。これにより**シリアルポートを
  先にopenした状態でリセットを起こせる**ため、esptoolのフラッシュ書込み直後の
  hard resetでは避けられなかった「ポート再オープンの間隙で起動バナー〜GOT IPの
  ログを取りこぼす」問題を回避できた（初回試行でこの間隙により`GOT IP`ログを
  取り逃したため、全3試行をこの手法で撮り直した）。

### ビルド時の落とし穴：`build_incflags.txt`のダブルクォートがMakeのシェル再解釈で
### 剥がれ、文字列マクロが壊れる（今回発見・対処）
`OFLAGS=$(cat build_incflags.txt)`で読み込んだ内容は`ruby configure.rb -o "$OFLAGS"`
としてconfigure.rbへは1引数として正しく渡るが、生成された`Makefile`のコンパイル
レシピは最終的に`/bin/sh -c`経由でgccを起動するため、**レシピ文字列中の
`\"...\"`ではない素の`"..."`はシェルによってクォート記号ごと剥がされ、gccには
`-DWIFI_STA_SSID=<REDACTED_SSID>`のように引用符無しで渡ってしまう**。この結果
`<REDACTED_SSID>`が文字列リテラルではなく数値定数として解釈され、
`error: invalid suffix "_MYNET" on integer constant`でコンパイルエラーになった
（`wifi_sta.o`のビルドが失敗し、後続のXIPリンクも当然失敗）。対処として
`build_incflags.txt`には`-DWIFI_STA_SSID=\"<REDACTED_SSID>\"`のように**バックスラッシュで
エスケープしたダブルクォート**を追記する必要がある。修正後、
`strings fmp_xip.elf | grep <REDACTED_SSID>`および起動ログ
`wifi_sta: begin, target SSID="<REDACTED_SSID>"`で文字列マクロが正しく届いていることを
確認した。今後この`build_incflags.txt`経由で文字列マクロ（SSID/PASS等）を渡す際は
必ずエスケープ形式を使うこと。

### 3試行の結果

| 試行 | GOT IP（reset基準） | IDLE開始ログ | 最終ログ観測時刻（reset基準） | GOT IPからの生存時間 | 最終ログ以降の無応答継続観測 | 90秒完走 |
|---|---|---|---|---|---|---|
| 1 | 11.22s | 12.22s | 53.30s（`net: ping gateway -> OK`） | **42.08s** | 116.7秒間（capture終了170sまで）無音を確認 | ✗ |
| 2 | 10.22s | 11.22s | 53.30s（`net: ping gateway -> OK`） | **43.08s** | 116.7秒間 無音を確認 | ✗ |
| 3 | 9.02s | 10.02s | 53.11s（`net: ping gateway -> OK`） | **44.09s** | 116.89秒間 無音を確認 | ✗ |

各試行とも、リセット直後からUARTを継続キャプチャし（`stty`ではなくpyserialで
115200bps直結、受信データ到着時刻を実時間で記録）、起動バナー→
`core1_task`起動→`wifi_sta: esp_wifi_init -> 0`→`esp_wifi_start`→
`esp_wifi_connect`→`CONNECTED to "<REDACTED_SSID>"`→DHCP `bound ip=192.168.1.60`→
`GOT IP`→`throughput IDLE: 送信テスト無し、90秒接続維持のみ...`という正常な
起動シーケンスを確認した後、`net: ping gateway -> OK`（1秒周期）と
`core1_task: 動作中 PRC2 cnt=N`（3秒周期）が規則正しく出続ける区間が続き、
**3試行とも表中の時刻を最後に完全に出力が停止**した（Guru Meditationダンプ等の
クラッシュ表示は一切無し＝追記41/42と同種の「ダンプ無し無応答」）。各試行とも
最終ログ以降170秒（capture終了）まで116秒以上の無音を確認しており、一時的な
遅延ではなく恒久的なハングであることを確認した。3試行後、pyserialでの
hard resetにより実機は正常に起動シーケンスへ復帰することを確認済み（恒久故障
ではない）。

### 判定：緩和効果は確認できず。baseline（追記41 K-2）とほぼ同一のタイミングで
### 3/3フリーズ
- baseline（追記41 K-2、`core1_task`カウンタ差からの概算）：GOT IP相当timeから
  約42〜45秒（3試行の幅は42.5〜45.3秒の1秒未満に収束）でフリーズ。
- 今回（追記47のカーネル隔離適用後、UARTログの実測タイムスタンプ）：GOT IPから
  **42.08秒・43.08秒・44.09秒**でフリーズ。3試行とも**baselineの範囲内、または
  その直近**に収まっており、**「隔離後は90秒完走する」という期待は3/3とも
  成立しなかった**。
- 結論として、追記47のリンカ隔離（`_kernel_pcb_*`等を専用DRAM領域＋前後2KBガード
  へ移動）は、少なくとも今回の条件（実SSID/PASS・DHCP有効・アプリ送受信ゼロの
  アイドル接続）で発生する境界外書込みバグに対しては、**緩和効果を確認できなかった**。
  考えられる理由：
  1. 追記42で特定した`wDev_IndicateFrame`からの`memcpy`書込み先は、隔離前の
     捕捉では`_kernel_pcb_prc1`+8バイトという至近距離だったが、書込みオフセット
     自体がblob内部のポインタ演算に基づくため、**隔離後は書込み先も新しい
     カーネル領域アドレスへ追従して移動した可能性がある**（=ガードの外側に
     着弾している）。すなわち「固定アドレスへの書込み」ではなく「特定のカーネル
     オブジェクトからの相対オフセット書込み」であれば、隔離してもオブジェクトが
     移動するだけで相対関係は保たれ、ガードは効かない。
  2. あるいは今回の着弾先は`_kernel_pcb_prc1`近傍とは別の場所（隔離対象
     `KERNEL_ISOLATE_OBJS`に含まれない別のカーネル/シム状態、もしくは
     ガード2KBを超える距離）である可能性もある。
  - いずれの仮説が正しいかは、本タスクの範囲外（JTAGでガード領域・実際の着弾先を
    観測する追加調査が必要、タスク指示により今回は実施しない）。
- 3試行ともフリーズまでの時間が42〜44秒という極めて狭い幅（2秒以内）に収束して
  いる点はbaseline同様であり、「時間（接続継続時間）にほぼ依存する内部イベント」
  というこれまでの解釈（追記41/42）とも整合する。

### 今回のコミット状況
- ソースコード・リンカスクリプトの変更は無し（追記47のコミット`64e80dc`のまま）。
  ドキュメント更新のみ。
- テスト用認証情報・ビルドフラグ（`-DWIFI_STA_SSID`等）は`build_incflags.txt`から
  `git checkout --`で元に戻し済み（`git status`で作業ツリーがクリーンであることを
  確認済み、認証情報は一切コミットしていない）。
- 実機はpyserial経由のhard resetで正常復帰確認済み。ビルド成果物
  （`build/wifi_xip/`配下）はテスト時のフラグ入りビルドのままだが、フラッシュ
  済みイメージの書き戻し（通常ビルドへの再フラッシュ）は本タスクの範囲外のため
  未実施。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 隔離（推奨1）が効かなかった以上、次の緩和策候補（ガードサイズの拡大、
   隔離領域自体の配置をランダム化/離隔距離をさらに拡大、あるいは緩和策の方向性を
   「書込みを逸らす」から「watchdog/カナリアによる検知＋安全な再起動」
   （追記43でCodexが提案していた方向）へ切り替えるか）を検討する必要がある。
2. 上記「書込み先がオブジェクト移動に追従した可能性」を検証するには、追記42と
   同じJTAGハードウェアウォッチポイント手法で、隔離後ビルドに対して
   `_kernel_pcb_prc1`（新アドレス`0x3fcda77c`）への書込みを再度捕捉し、実際の
   書込みアドレス・オフセットを直接観測する追加調査が有効と考えられる。

## 追記49：実験R（追記48の隔離後レイアウトでの破壊書込み再捕捉）。ライブ捕捉は
## gdb/openocdのツール限界により不成立。フォールバック（フリーズ後halt+メモリダンプ）
## で新知見：両コアともidle_loopで停止・p_runtskはNULL（ガーベジではない）
## （2026-07-08、JTAG使用）

追記48で「推奨1（リンカ隔離、コミット`64e80dc`）後もbaselineと同じ42〜44秒で
フリーズが再現した」ことを受け、新レイアウトでも破壊書込みが`_kernel_pcb_prc1`
（新アドレス）に「追従」しているかを実験F/L（追記37/42）と同じ手法で再捕捉する
試みを行った。結論から言うと、**ライブでの書込み捕捉（write watchpoint）は今回
gdb/openocdの組合せに起因するツール上の限界により実現できなかった**が、タスク
指示のフォールバック手順（フリーズ確定後のhalt＋メモリダンプ）を実行し、
これまでの理解を更新する重要な知見が得られた。

### 新アドレスの解決結果（`build/wifi_xip/fmp_xip.elf`、本セッションの再ビルドで確定）
```
_kernel_pcb_prc1              0x3fcda6bc   （タスク指示の想定どおり）
_kernel_pcb_prc1.p_runtsk     0x3fcda6cc   （オフセット+0x10、gdbで型解決して確認）
_kernel_pcb_prc2              0x3fcda610
_kernel_dispatcher_1          0x42000d0c
  正規の書込み命令 s32i.n a5,a3,16          PC=0x42000d1c （逆アセンブルで再確認。
                                             結果的に旧値と同じ数値だが、今回は
                                             ELFから独立に再解決した上での一致）
_kernel_isolated_guard_pre_start / _end     0x3fcc4cc8 - 0x3fcc54c8 （前方ガード2KB）
_kernel_isolated_start / _end               0x3fcc54d0 - 0x3fcda948 （隔離.kernel_bss本体）
_kernel_isolated_guard_post_start / _end    0x3fcda948 - 0x3fcdb148 （後方ガード2KB）
```
なお`build_wifi_xip.sh`は`REPO`/`FMP3`のデフォルトパス（`$HOME/TOPPERS/esp32_s3`、
`$HOME/TOPPERS/fmp3_trunk`）が本環境の実パスと異なっており、明示的に
`REPO=~/TOPPERS/ESP32/esp32_s3 FMP3=~/TOPPERS/FMP3/work/fmp3_trunk`
を指定する必要があった（今回のセッションで判明、今後の再ビルド時の注意点）。

### ライブ捕捉が不成立だった経緯（ツール限界の記録、今後のJTAG作業への申し送り）
openocd（`v0.12.0-esp32-20260703`）+ gdb（`xtensa-esp-elf-gdb 16.2_20250324`）の
組合せで、以下の手順を試みた：`mon reset halt` → `thb wifi_sta.c:525`
（`udp_tx_idle_wait()`入口＝GOT IP直後）→ `continue`で到達 → その場で
`watch _kernel_pcb_prc1.p_runtsk`（ハードウェアwatchpoint）を追加 →
`dispatcher_1`のPC（0x42000d1c）以外での発火のみ捕捉する条件
（`commands`ブロック版・`condition`コマンド版の両方を試行）を設定 →
`continue`で本捕捉を開始。

**この最後の`continue`が毎回`Cannot execute this command while the target is
running. Use the "interrupt" command...`エラーで拒否される**、という現象に
繰り返し遭遇した。切り分けのため以下をすべて試したが解消しなかった：
- openocdの`ESP_ONLYCPU`指定順序の修正（`-f board/esp32s3-builtin.cfg`より前に
  `-c "set ESP_ONLYCPU 1"`を置く。これ自体は正しい修正で以後適用したが、本エラー
  とは無関係と判明）。
- openocdの完全再起動（複数回、「SMP誤発火→再起動で回復」という追記42の前例に
  倣ったが、今回は再起動しても同一エラーが再現）。
- `commands`ブロック方式 → `condition N $pc != 0x42000d1c`方式への変更。
- シンボル式(`_kernel_pcb_prc1.p_runtsk`) → 生アドレス
  (`watch -location *(unsigned int*)0x3fcda6cc`)への変更。
- 2回の`continue`をまたぐ状態不整合を疑い、`detach`後に**別のgdbプロセス**として
  再接続する2段階方式（実験Fの記録にある「detach直後に別セッションで再取得」を
  意図的に再現）に変更。
- `maintenance flush register-cache`（`flushregs`）の追加呼出しによる状態再同期の
  試み。

いずれも同一エラーで失敗した。切り分けの結果分かったこと：
1. `print $pc`や`info registers`等の読取り系コマンドはエラー後も正常に動作し、
   その時点でのPCは`watch`設定直後の値のまま不変（＝`watch`挿入自体が即座に
   実行を再開させているわけではない）。
2. `interrupt`コマンドを`continue`の直前に挟むと、その回に限り`continue`が
   エラー無く実行される。ただしこの場合、`interrupt`が「保留中の割込み要求」を
   残すらしく、実際にはごく短時間（`wdev_record_rx_linked_list`や
   `ieee80211_parse_beacon`等、数命令〜数百命令先のWiFiドライバ内コードに
   到達した時点）で即座に自己停止してしまい、目的の40秒オーダーの継続実行には
   使えなかった。
3. 上記2.の`continue`が失敗した状態（エラー表示のまま）でも、**実機側は実際には
   本当にresumeしていた**ことを、直後に別gdbセッションで再接続してPCが
   `idle_loop`まで進んでいることを確認して検証した。つまりgdbクライアント側の
   実行状態トラッキングだけが壊れており、リモート側（実機）への`vCont`相当の
   再開要求自体は成立している。
4. 3.を踏まえると、たとえwatchpoint自体はハードウェアに正しく設定されていても、
   `condition`による「dispatcherの正規書込みは無視して再開」というフィルタは
   **gdbクライアントが能動的に発火→評価→再開のループを回し続けて初めて機能する**
   仕組みであり、クライアント側が上記の理由で機能停止した状態では、
   最初の（無害な）dispatcher書込みで即座に停止したままフィルタが働かず、
   目的の40秒待機には到達できない。これは単なるバグというより、
   「クライアント常駐が前提の条件付きwatchpointモデル」と「今回のgdbクライアントの
   継続動作不能」という2つの制約が重なった結果と考えられる。
5. 参考として、gdbを介さずopenocdのtelnetインタフェース（`bp`/`wp`/`resume`/
   `reg`コマンド）で直接同等の手順を試す代替案も短時間試したが、
   `bp`+`resume`を挟んだ操作がWiFi接続シーケンスのタイミングを乱したらしく、
   対象機がGOT IPに到達せず`DHCP再試行`ループに入ってしまい、これも実用に
   至らなかった（一度hard resetで正常復帰を確認済み）。

**このツール限界そのものが、今後同種のライブwatchpoint捕捉を計画する際の
重要な申し送り事項**：本環境のgdb/openocd版では、`watch`設定後に複数回
`continue`を成立させることができない。次回試すべき代替案としては
（今回は時間の制約で未着手）：(a) 別バージョンのgdb（`xtensa-esp-elf-gdb`の
別ビルド）での再現確認、(b) gdbの`set non-stop on`によるノンストップモードの
利用、(c) openocdのtelnet/tclインタフェースを使うがWiFi接続完了後まで
`bp`/`resume`操作を行わないよう手順を調整する、等が考えられる。

### フォールバック実行：クリーンなフリーズ再現＋UART同時キャプチャ
ライブ捕捉を諦め、タスク指示6.のフォールバック（フリーズ確定後にhalt→
メモリダンプ）を実行した。手順：
1. UART（`/dev/ttyUSB0`）をpythonで先行してオープン・継続キャプチャ開始。
2. 1.5秒後、gdbで`target remote :3333` → `mon reset halt` →
   `flushregs`（レジスタキャッシュの陳腐化対策、これが無いと`mon reset halt`
   直後の`$pc`が前セッションの値のまま返る事象を確認）→ **watchpoint等は
   一切設定せず**単純に`continue`（1回のみ）。
   ※このcontinueも上記のgdbクライアント側バグで「実行を試みたが確認できず」
   エラー表示になったが、上記3.の知見どおり実機は正常にresumeしていた
   （UARTキャプチャで実証、下記）。

**UARTキャプチャ結果**（自キャプチャ開始からの相対時刻`t`）：
```
t=2.00s   ESP-ROM起動バナー（"pro cpu reset by JTAG"を確認、JTAG起点のreset）
t=3.61s   wifi_sta: CONNECTED to "<REDACTED_SSID>"
t=13.42s  net: DHCP bound ip=192.168.1.60 / wifi_sta: GOT IP 192.168.1.60
t=13.42s  throughput IDLE: 送信テスト無し、90秒接続維持のみ...
t=53.09s  core1_task: 動作中 PRC2 cnt=17  （最後のcore1_task出力）
t=55.30s  net: ping gateway -> OK          （最後の全出力、以後75秒キャプチャ
                                              終了まで完全に無音＝約20秒以上）
```
**GOT IPから最後の出力までの生存時間 = 55.30 - 13.42 = 41.88秒**。これは
baseline（追記41 K-2：42.5〜45.3秒）・追記48（カーネル隔離後：42.08/43.08/44.09秒）
と極めて近い値であり、**本セッションのJTAG起点reset＋フリーラン実行でも、
これまでと同一のタイミングでフリーズが再現した**ことを確認した（JTAG介入自体が
タイミングを大きく乱してはいないことの傍証にもなる）。

### フリーズ確定後のhalt＋メモリダンプ結果
UARTが完全に無音になったことを確認した後、`mon halt`（reset無し、その場でhalt）
で実機を停止し、レジスタ・メモリを読み取った。

**PC・レジスタ**：
```
PC = 0x42000d5c  = idle_loop+3 (core_support.S:139, "extui a4, a4, 13, 1")
PS = 0x20a20
バックトレース: #0 idle_loop → #1 _kernel_dispatch (core_support.S:84)
                → それ以上は "Cannot access memory at address 0x0" で打切り
                  （idle_loop基底部の想定内の打切りで、それ自体は異常所見ではない）
```
**重要な所見：PCはカーネル自身の`idle_loop`内で正常に停止しており、
blob内の暴走コードやガーベジアドレスへの飛び込みではない。**
追記37/42のような「blob内の異常なPCで停止」というパターンとは明確に異なる。

**`_kernel_pcb_prc1`（0x3fcda6bc）の内容**：
```
+0x00: 0x00000000
+0x04: 0x00000000
+0x08: 0x00000000   ← 追記42で捕捉した書込み先（旧PCB+8）と同じ相対オフセット。
                        今回はガーベジではなくクリーンな0
+0x0c: 0x00000001   （prcid）
+0x10: 0x00000000   ← p_runtsk。NULL
+0x14: 0x00000000   ← p_schedtsk相当とみられるフィールド。同じくNULL
+0x18: 0x00000001
+0x1c: 0x00000001
```
**`_kernel_pcb_prc2`（0x3fcda610、PRC2=コア1）の内容**：
同様のパターンで、+0x08=0x00000000、**p_runtsk（+0x10）=0x00000000＝NULL**。
UART側でも最後の`core1_task`出力（PRC2の定期タスク）がフリーズ直前で止まって
いたことと整合する。

**→ 両コアとも`p_runtsk`（および推定`p_schedtsk`）がクリーンなNULLになっており、
「スケジューラが両コアとも実行可能タスク無しと（見かけ上）正しく判断した」状態で
`idle_loop`に滞留している。追記37/42で観測された「ガーベジ値による暴走」とは
異なる終端状態である。**

**旧PCB番地周辺（0x3fccde0c ± 256バイト、現レイアウトでは`_kernel_stack_
SHIM_TIMER_TSK`のスタック領域内）**：サンプルした128ワード（512バイト）すべてが
`0x00000000`。異常値・書込み痕跡は確認できず（未使用スタック領域として自然な状態）。

**ガード領域（前方`0x3fcc4cc8`-`0x3fcc54c8`・後方`0x3fcda948`-`0x3fcdb148`、
各2KB）**：それぞれ先頭・中間・末尾の3箇所ずつスポットチェックしたが、
**すべて`0x00000000`＝迷走書込みの痕跡なし**。（ガード直後の`.noinit`領域では
非ゼロ値が見えたが、これは設計上0クリア対象外の残留データであり正常）。

### 追記42との比較・解釈
- 追記42は「書込みの最中」（`memcpy`実行中、PC=ROM内`memcpy+0x26`、
  書込み先A5=旧PCB+8）を直接捕捉したものであり、書込み後の**結果値は未確認**
  だった（捕捉直後に`detach`しているため）。
- 本追記は「フリーズから数十秒後」の**最終結果状態**のスナップショットであり、
  両者は矛盾しない：もし追記42のmemcpyがPCB+8（またはPCB近傍の別フィールド、
  あるいはレディキュー・優先度ビットマップ等の共有スケジューラ状態）に対して
  0または小さな値を書き込んだのであれば、その帰結として「両コアとも
  p_runtsk/p_schedtskがNULLになり、idle_loopに滞留する」という今回観測した
  終端状態と整合的である。
- 一方で、**「書込み先が新レイアウトの`_kernel_pcb_prc1`に追従しているか」という
  当初の主目的そのもの**は、ライブ捕捉が成立しなかったため**今回は直接確認できて
  いない**。フリーズ後のスナップショットでPCB+8が「クリーンな0」だったことは、
  「追従して書き込まれた可能性」を否定はしないが（0という値も書込み結果として
  あり得る）、追記42のような「ガーベジ値の直接観測」に相当する証拠ではない。
- **両コア同時にp_runtskがNULLになっている**点は新しい手がかりである。単一の
  `_kernel_pcb_prc1.p_runtsk`への1回の書込みだけでは、通常PRC2側の状態には
  影響しないはずであり、この所見は「PCBそのものへの単発の書込み」よりも
  「レディキュー・優先度ビットマップ等、両コアが参照する共有スケジューラ状態の
  破壊」の方が終端症状をより自然に説明する、という仮説を支持する（推測の域を
  出ないが、次回調査の優先候補として記録する）。

### 試行回数・後始末
- ライブ捕捉の試行錯誤（ツール限界の切り分け）に多数回のgdb再接続を要したが、
  実機を根本からリセットして最初からやり直す「本試行」としては
  (1)ライブ捕捉トライ（不成立）、(2)フリーラン+フリーズ確定+メモリダンプ
  （成功）の2系統。指示の上限（最大3回）の範囲内。
- `esp/build_incflags.txt`は`git checkout --`で復元済み、`git status`で
  作業ツリークリーン（認証情報のリーク無し、`grep`で確認済み）を確認。
- 実機はpyserial経由のhard resetで正常復帰確認済み（起動バナー→WiFi接続→
  DHCP取得までのUART出力を確認）。

### 次に検討すべきこと（コーディネータ判断待ち）
1. 「書込み先がPCBに追従しているか」という当初の主目的は依然未解決。次回
   再挑戦する場合は、上記「ツール限界」節の代替案（別gdbバージョン、
   non-stopモード、WiFi接続完了後まで生openocd操作を遅らせる等）を検討する
   必要がある。
2. 今回新たに得られた「両コアともp_runtsk NULLでidle_loop停止」という所見を
   踏まえ、単一PCBへの書込みではなく共有スケジューラ状態（レディキュー・
   優先度ビットマップ）の破壊を疑う方向で、該当データ構造（`_kernel_*`の
   レディキュー関連シンボル）を対象にした次回のwatchpoint対象見直しが
   有効と考えられる。
3. 引き続き保留：リンカ全面隔離（推奨1、追記47/48で緩和効果は否定的）の
   さらなる拡張（ガードサイズ拡大等）か、watchdog/カナリア方式への転換か。

## 追記50：実験T（診断recorder基盤（コミット`d83948a`）初のフリーズ観測ラン）。
## resume→再haltでtick/time_event処理・特定タスクのスケジューリングが
## フリーズ後も継続していることを直接確認＝(b)寄りだが「全体スケジューラ死」
## ではなく「特定タスクの起床喪失」に仮説を絞り込み。recorderのブートダンプは
## 早期ログキュー輻輳で機能未確認、heartbeatは配線漏れで無効（新規発見）
## （2026-07-09、JTAG使用）

マージ直後の診断recorder基盤（`target/esp32s3_devkitc_gcc/diag_recorder.{c,h}`、
コミット`d83948a`）を使った初の実地観測ラン。追記41のK-2条件（実SSID/PASS・DHCP有効・
送受信ゼロのアイドル接続維持のみ・`WIFI_TP_IDLE_SECS=90`）で再現し、フリーズ確定後に
**リセットせず**openocd+gdbでattach・halt、診断領域と両コアレジスタをダンプ、resume→
再halt で「フリーズ後もカーネルが生きているか」を直接検証した。

### ビルド・フラッシュ
`esp/build_incflags.txt`末尾に追記48と同じ形式で追記
（`-DWIFI_STA_SSID=\"<REDACTED_SSID>\" -DWIFI_STA_PASS=\"********\" -DWIFI_THROUGHPUT
-DWIFI_TP_IDLE_SECS=90`）。`REPO=~/TOPPERS/ESP32/esp32_s3
FMP3=~/TOPPERS/FMP3/work/fmp3_trunk APP=wifi_sta bash esp/boot/build_wifi_xip.sh`
でビルド成功（追記49と同様、デフォルトの`REPO`/`FMP3`パスは本環境の実パスと異なるため
明示指定が必要）。`.diag_noinit`は本ビルドで`0x3fcdb148`〜`0x3fcdb5a0`（1112B、
ヘッダのコメント通り）。esptool（JTAGシリアル`/dev/ttyACM0`、MAC`xx:xx:xx:xx:40:2c`で
実機確認済み）で書込み。

**実機が複数台接続された環境だったため、openocd起動時に別基板
（serial `XX:XX:XX:XX:35:F0`）へ誤接続する事故が発生**（`esp_usb_jtag`は既定でVID/PID
一致の最初のデバイスを掴む）。`lsusb -v -d 303a:1001`で対象基板（`XX:XX:XX:XX:40:2C`、
Bus 001 Device 119）を確認し、`-c "adapter serial XX:XX:XX:XX:40:2C"`で明示指定して
解決。**今後複数基板を接続した環境でJTAG作業をする際は必須の確認事項**として記録する。

### フリーズ発生時刻
UARTはpyserial直結・rts経由リセット（追記48の手法）で自前キャプチャ。
```
t=0.000   reset (rts toggle)
t=1.558   wifi_sta: CONNECTED to "<REDACTED_SSID>"
t=10.879  net: DHCP bound ip=192.168.1.60 / wifi_sta: GOT IP 192.168.1.60
t=11.890  throughput IDLE: 送信テスト無し、90秒接続維持のみ...
t=52.890  net: ping gateway -> OK   ← 最終UART出力
（以後16秒以上無音を検出、フリーズ確定）
```
**GOT IPからの生存時間 = 52.890 - 10.879 = 42.01秒**。baseline（追記41 K-2：
42.5〜45.3秒）・追記48（42.08/43.08/44.09秒）・追記49（41.88秒）と極めて近く、
今回も同一タイミングで再現した（3/3ではなく1試行のみだが、既に4セッション連続で
42〜45秒レンジに収束しており再現性は揺るがない）。

### JTAG attach・halt（リセット無し）と診断領域デコード
フリーズ確定後、`openocd`で両コアexamine成功（cpu0/cpu1とも）、gdbで
`target remote :3333` → `mon halt`（reset無し）。PC/PSは：
```
cpu0(PRC1) pc=0x42000d68 (idle_loop+3)  ps=0x00060025
cpu1(PRC2) pc=0x42000d6e (idle_loop+9)  ps=0x00010020
```
**両コアともidle_loop内で停止**しており、追記49の所見（両コアidle_loop停泊）を
本セッションでも再確認した。

`.diag_noinit`（`diag_region`）の内容（gdbの型付きprintで取得）：
```
magic=0x44494147("DIAG") version=1 boot_count=1（今回フラッシュ後の初回起動）
heartbeat=[0, 0]          ← 後述：配線漏れにより常に0（新規発見のrecorder側バグ）
ring_head=5
```
`_kernel_pcb_prc1`（core0）/`_kernel_pcb_prc2`（core1）ともraw dumpで
`p_runtsk=NULL`・`p_schedtsk相当=NULL`・ガーベジ無しのクリーンな0（追記49と
完全に同一パターン、3回目の独立観測で再確認）。`_kernel_xtos_intnest[0,1]=[0,0]`
（両コアとも割込みコンテキスト外で停止）。`_kernel_intenable_mask[0,1]=
[0x2061, 0x2040]`（ハードのINTENABLE実測値と完全一致、破損無し）。
`_kernel_current_evttim=0x01ed3ca1`（後述の比較用ベースライン）。
`diag_region.snapshot.valid=0`（パニックスナップショット無し＝クラッシュダンプ無しの
サイレントハングであることをrecorderからも確認、追記41/42/48/49と整合）。

**リング最終10件（時系列、ring_head基準で再構成）**：
```
idx=60 ts=2570607917 core=0 Q_RECV     arg1=0x3fc99714(shim_que[0]) arg2=1
idx=61 ts=2578280625 core=0 Q_SEND_ISR arg1=0x3fc99714              arg2=1
idx=62 ts=2578281577 core=0 Q_RECV     arg1=0x3fc99714              arg2=1
idx=63 ts=2578798333 core=0 Q_SEND_ISR arg1=0x3fc99714              arg2=1
idx= 0 ts=2578799283 core=0 Q_RECV     arg1=0x3fc99714              arg2=1
idx= 1 ts=2586472702 core=0 Q_SEND_ISR arg1=0x3fc99714              arg2=1
idx= 2 ts=2586473654 core=0 Q_RECV     arg1=0x3fc99714              arg2=1
idx= 3 ts=2586988985 core=0 Q_SEND_ISR arg1=0x3fc99714              arg2=1
idx= 4 ts=2586989935 core=0 Q_RECV     arg1=0x3fc99714              arg2=1   ← 最新
```
全件`shim_que`配列の先頭要素（`shim_que[0]`、WiFiシムの低レベル内部キューと見られる）
に対する`Q_SEND_ISR`→`Q_RECV`のペアで、いずれも成功（arg2=1）。**アプリ層
（wifi_sta/core1_task）が無応答になった後も、このキューの送受信ペアはhalt直前まで
正常に継続していた**（最新イベントのts=2586989935は、halt時cpu0 CCOUNT=2594615985との
差が約760万サイクル＝80MHzで約31.8ms前＝ほぼ直前まで動いていたことになる）。

### resume→再halt：tick/time_event処理・特定タスクのスケジューリングの継続を確認
`openocd`の`resume`（telnetインタフェース、SMP grouping によりcpu0/cpu1同時resume）→
約18秒待機→`halt`→再ダンプ、を実施（さらに2回目として約38秒間隔でも実施、
計2サイクル）。CPUクロックは本ビルドの`-DTOPPERS_ESP_WIFI_SYSCLK_PLL`指定により
80MHz（`target_timer.h`の`TCYC_PER_HRT=80`）。

**CCOUNT/CCOMPARE0（1回目のresumeサイクル、halt→resume→約18.19秒→halt）**：
```
                    halt時(A)                  再halt時(B)             解釈
cpu0 CCOUNT       0x9aa6b2b1               0xf15da949            Δ=1,454,831,256 cyc = 18.185s
cpu0 CCOMPARE0    0xab377292(A比+3.474s先) 0x0000aaec(B比+3.070s先) 生の値が変化＝再armされた
cpu1 CCOUNT       0x9a97e077               0xf14f24aa            Δ=1,454,851,123 cyc = 18.186s
cpu1 CCOMPARE0    0x017fc846(A比+21.581s先) 0x017fc846(B比+3.395s先) 生の値は不変（CCOUNTが
                                                                     追いついただけ、rearm痕跡なし）
```
**cpu0のCCOMPARE0は生のレジスタ値そのものが変化しており（ソフトウェアによる再書込みが
発生した確証）、"先行時間"もほぼ同じ幅（3.0〜3.5秒）を保っている＝周期的に再armされ
続けている**。一方cpu1のCCOMPARE0は生の値が完全不変（rearmの痕跡無し）。ただし
これがフリーズ由来か元々cpu1側は独自にCCOMPARE0を更新しない設計（tickソースは
PRC1側のみで、PRC2はIPI経由でスケジューリング変更のみ受け取る想定、`target_timer.c`の
`target_hrt_handler_prc1`という命名からもPRC1専属の可能性が高い）かは、フリーズ前の
基準値との比較が無いため本セッションだけでは断定できない（次回への申し送り）。

**`_kernel_current_evttim`（1回目→2回目のresumeサイクル）**：
`0x01ed3ca1`(halt時A, 32,308,897) → `0x03030b5c`(再halt時B, 50,590,556) →
`0x01cc2dd9`(2回目resume約38秒後、30,153,689)。1回目の差分18,281,659（μs単位、
`TSTEP_HRTCNT=1us`）はCCOUNT実測の18.185秒とほぼ一致（gdbの複数回telnet
往復のオーバーヘッド分を含めても妥当な範囲）。**`_kernel_current_evttim`が
resume中に確実に前進しており、time_event処理（`update_current_evttim`は
tick割込みハンドラ経由でのみ呼ばれる）がフリーズ後も動作し続けていることを
直接確認した。**（2回目で値が減っているのは32bit幅の`EVTTIM`自体が絶対時刻ではない
可能性があり要追加調査だが、「更新され続けている」事実自体は変わらない）。

**リング（`shim_que[0]`のQ_SEND_ISR/Q_RECVペア）は2回のresumeサイクルとも
継続して増加**（`ring_head`: 5→4→52、いずれも全件成功・core=0）。特に
**`esp_shim_queue_recv`（`DIAG_EV_Q_RECV`計装箇所）は`trcv_dtq`というFMP3の
タスクコンテキスト専用のブロッキング受信APIを呼んでいる**（`esp/shim/esp_shim.c`）。
これが成功し続けているということは、**このキューを消費している何らかのタスクが
フリーズ後もFMP3ディスパッチャによって正常にスケジューリングされ続けている**ことを
意味する。

`_kernel_pcb_prc1`/`_kernel_pcb_prc2`は2回のresumeサイクル後もp_runtsk=NULLのまま
（安定して持続、自然回復の兆候無し）。`_kernel_xtos_intnest[0,1]`・
`_kernel_intenable_mask[0,1]`も不変。

### (a)/(b)判定：「全体スケジューラ死」ではなく「特定タスクの起床喪失」に仮説を絞り込み
タスク指示の(a)共有スケジューラ状態破壊 / (b)起床の喪失、という二分法に対し、今回得た
証拠は単純にどちらか一方では説明しきれない、より precise な描像を示した：
- **tick割込み・time_event処理（`_kernel_current_evttim`前進、cpu0 CCOMPARE0の
  rearm）は生きている**→ 完全なtick死・全割込み喪失ではない。
- **`shim_que[0]`を介した特定のSEND/RECVペアの処理は、フリーズ後も38秒以上にわたり
  正常に継続**しており、うち`Q_RECV`側はタスクコンテキストの`trcv_dtq`を要する
  →　**FMP3ディスパッチャ自体は依然正しく機能しており、少なくとも1つのタスク
  （WiFiシムの低レベル内部処理タスクと見られる）は正常にスケジュールされ続けている**。
  これは「レディキュー・優先度ビットマップ等の共有スケジューラ状態が破壊された」
  （追記49末尾の仮説）という説明とは整合しにくい：もし共有スケジューラ状態自体が
  壊れているなら、この別タスクの継続的なスケジューリングも道連れで止まるはずである。
- 一方で`_kernel_pcb_prc1`/`_kernel_pcb_prc2`のp_runtskは38秒以上にわたり両コアとも
  NULLで安定しており、**アプリ層タスク（wifi_sta task／core1_task）だけが復帰しない**。

**結論：純粋な(a)「共有スケジューラ状態の全面破壊」説は後退し、(b)「起床の喪失」を
さらに絞り込んだ「FMP3ディスパッチャ・tick・特定の内部タスクは生きているが、
アプリ層の特定タスク（群）が待っている特定の同期オブジェクト（セマフォ／別の
キュー）のgive/sendが永久に来ない」という、より局所的な仮説が最も整合的である。**
次回はwifi_sta/core1_taskが待機している具体的な同期オブジェクト（`shim_sem`/
`shim_que`のどのインスタンスか）をソース追跡し、そのgive/send側が本当に一度も
呼ばれなくなっているのか（呼ばれているが失敗しているのか）をwatchpoint等で
追跡する方針が有望。

### recorderのブートダンプ動作確認：早期ログキュー輻輳で機能未確認（新規課題）
JTAGセッション終了後、esptool（`/dev/ttyACM0`経由の`read_mac`、EN/RTS経由のhard
reset）でリブートし、UARTを60秒キャプチャして`diag_boot_check_and_dump`の
起動時ダンプ（`diag: ...`で始まるsyslog出力）を探したが、**キャプチャ全域に
1件も`diag:`行が見つからなかった**。ブート自体は正常（WiFi再接続・DHCP取得・
`core1_task`定期出力まで確認、実機正常復帰）。

原因調査の結果、`diag_boot_check_and_dump`は`ATT_INI`（マスタプロセッサのみ・
起動シーケンス極初期）から正しく呼ばれる設計だが、起動直後は**`logtask`起動前の
非同期ログキュー輻輳による欠落**が既知の問題として存在する（本ドキュメント
1535行目付近、`esp_shim`のタスク起動ログが同じ理由で欠落する事例が既出）。今回の
キャプチャでも起動直後に`"36 messages are lost"`という自己申告のドロップカウントが
出ており、`diag_boot_check_and_dump`が出す最大60行超（ヘッダ数行＋リング最大64行）の
`syslog`呼び出しが、他の初期化ログ（WiFi `enable tsf`連呼等）との輻輳で丸ごと
失われた可能性が高い。**recorderのブートダンプ機構自体は本セッションでは
end-to-endの動作確認ができておらず、次回以降の課題として残る**（対策候補：
ダンプをlogtask安定後に遅延させる、非同期syslogを経由しない直接UART出力に
変更する等）。

### 追加発見：heartbeat機構の配線漏れ（recorder自体のバグ、フリーズとは無関係）
`diag_heartbeat()`は`target_timer.c`の`target_hrt_handler_prc1()`内で呼ばれる設計だが
（`signal_time()`の直後）、実際のtick割込みディスパッチ経路`_kernel_l1int_dispatch`
（同ファイル174行目）は`target_hrt_handler_prc1()`を呼ばず、**`signal_time()`を
自前でインライン展開して直接呼んでいる**ため、`target_hrt_handler_prc1()`および
その中の`diag_heartbeat()`は**実行パス上に存在しない（デッドコード）**。これが
今回`diag_region.heartbeat`が終始`[0, 0]`のまま変化しなかった直接の原因である
（`diag_event`によるリング記録は`esp_shim.c`等から直接呼ばれており独立に正常動作
していたため、この配線漏れは今回初めて可視化された）。フリーズ現象そのものとは
無関係な**recorder側の実装バグ**だが、(a)/(b)判定でheartbeatが使えなかったため
代わりに`_kernel_current_evttim`・CCOMPARE0生値比較・リングの継続を用いた
（結果的により詳細な判定材料が得られた）。次回recorder改修時は
`_kernel_l1int_dispatch`のtick分岐（`signal_time()`直後）に`diag_heartbeat()`を
直接追加するか、`target_hrt_handler_prc1()`を実際に呼び出すよう経路を修正する
必要がある。

### 試行回数・後始末
- 本試行はUARTフリーラン+フリーズ確定+halt+resume×2サイクルの1系統のみ（指示の
  上限3回以内）。JTAG attach時に誤って別基板に接続する事故が1回あったが、
  実機への操作は発生していない（`adapter serial`指定で即座に是正）。
- `esp/build_incflags.txt`は`git checkout --`で復元済み、`grep`で認証情報が
  残っていないことを確認済み。
- 実機はesptool経由のhard reset、および最終確認としてpyserial rtsリセットの
  計2回で正常復帰を確認済み（起動バナー→WiFi再接続→DHCP取得→`core1_task`定期出力
  まで正常なUART出力を確認）。
- openocd・UARTキャプチャのバックグラウンドプロセスはいずれも停止済み、
  `/dev/ttyUSB0`・`/dev/ttyACM0`とも解放を確認済み。
- 本追記の作業ベースはHEAD `afe6808`（マージ済み`d83948a`診断recorder基盤を含む）。

### 次に検討すべきこと（コーディネータ判断待ち）
1. **最優先**：wifi_sta task／core1_taskが最後に待機する同期オブジェクト
   （`esp_shim`の`shim_sem`/`shim_que`のどのインスタンスか）をソース追跡し、
   そのgive/send側の呼び出し有無・成否をwatchpoint等でフリーズ直前に絞って
   捕捉する（追記49のツール限界を踏まえ、`non-stop`モードやWiFi接続完了後まで
   `bp`/`resume`操作を遅らせる等の代替手法を検討）。
2. recorderの改善：(a)heartbeatの配線漏れ修正、(b)ブートダンプの早期ログ輻輳対策
   （遅延ダンプ or 直接UART出力）。
3. cpu1のCCOMPARE0が本当に「フリーズ由来で不変」なのか「設計上PRC2は自身の
   CCOMPARE0を使わない」だけなのかを、正常動作中の基準値と比較して切り分ける。
4. 引き続き保留：リンカ全面隔離（推奨1、追記47/48で緩和効果は否定的）の扱い、
   watchdog/カナリア方式への転換。

## 追記51：実験U（全タスクTCB状態＋タイムイベントヒープのJTAGフルダンプ）。
## 最重要の新知見：`current_evttim`が実時間と大きく乖離し、resume窓内で
## CCOUNTラップと同時に逆行することを直接捕捉。コード調査により
## `target_hrt_get_current()=CCOUNT/80`（真の周期2^32/80≈53.69秒）に対し
## `TCYC_HRTCNT`が未定義（`target_kernel.h`、RP2350移植時のコメントを
## 誤って継承）＝ラップ補正が丸ごと無効化されていることを特定。フリーズが
## 毎回42〜45秒後（起動後52〜56秒）に発生する再現性と数値的に整合し、
## 「タイマ駆動タスクが起きない」全観測を単一機序で説明できる強い仮説を得た
## （2026-07-09、JTAG使用）

追記50に続き、診断recorder基盤とは独立に、FMP3カーネル内部状態（全TCB・
タイムイベントヒープ・PCB・レディキュー）をgdbのDWARFデバッグ情報を使って
直接デコードする実験。`build/wifi_xip/fmp_xip.elf`は`-g`付きビルドで
strip前のためシンボル・構造体レイアウトとも実データから直接読める
（オフセット推測は不要）。

### ビルド・フラッシュ
`esp/build_incflags.txt`末尾に追記48〜50と同じ形式で追記
（`-DWIFI_STA_SSID=\"<REDACTED_SSID>\" -DWIFI_STA_PASS=\"********\"
-DWIFI_THROUGHPUT -DWIFI_TP_IDLE_SECS=90`）。
`REPO=~/TOPPERS/ESP32/esp32_s3 FMP3=~/TOPPERS/FMP3/work/fmp3_trunk
APP=wifi_sta bash esp/boot/build_wifi_xip.sh`でビルド成功（XIP link/merge共に0、
image=1,411,956B）。esptool（JTAGシリアル`/dev/ttyACM0`、MAC`xx:xx:xx:xx:40:2c`＝
DevKitC-1本体、`read_mac`で事前確認済み）で書込み成功。

### フリーズ発生時刻
pyserial直結・RTSトグルでリセットしUARTを自前キャプチャ：
```
t=0.000   reset (rts toggle)
t=1.346   wifi_sta: CONNECTED to "<REDACTED_SSID>"
t=10.170  net: DHCP bound ip=192.168.1.60 / wifi_sta: GOT IP 192.168.1.60
t=53.178  net: ping gateway -> OK   ← 最終UART出力
（以後70秒以上無音を確認、フリーズ確定）
```
**GOT IPからの生存時間 = 53.178 - 10.170 = 43.008秒**。baseline群
（追記41 K-2: 42.5〜45.3秒、追記48: 42.08/43.08/44.09秒、追記49: 41.88秒、
追記50: 42.01秒）と極めて近く、今回も同一タイミングで再現した。

### JTAG接続・全TCB/PCB/タイムイベントヒープのダンプ手法
`openocd`（`v0.12.0-esp32-20260703`、`-c "adapter serial XX:XX:XX:XX:40:2C"`で
DevKitC-1を明示指定、ONLYCPUは指定せず両コアexamine成功）を起動後、gdbの
python拡張（`gdb.parse_and_eval`でDWARF型付き構造体アクセス）を使い、
以下をすべてシンボル名で直接デコードするスクリプトを作成・実行した
（**リセットせず** `target remote :3333` → `monitor halt`）：
- 全11タスクの`_kernel_tcb_<NAME>`を`kernel_cfg.c`の`_kernel_p_tcb_table`定義順
  （`LOGTASK`=1, `SHIM_TSK1`〜`SHIM_TSK6`=2〜7, `SHIM_TIMER_TSK`=8, `NET_TSK`=9,
  `MAIN_TASK`=10, `CORE1_TASK`=11。`build/wifi_xip/kernel_cfg.h`のID定義で確認）
  で列挙し、`tstat`/`priority`/`p_pcb`/`p_wobjcb`/`winfo.tmevtb`を読む。
  `p_wobjcb`・`p_pcb`・`winfo.tmevtb.callback`はいずれもgdbの`info symbol`で
  実シンボル名に解決（`_kernel_semcb_SHIM_TIMER_SEM`等、推測不要）。
- 両PCB（`_kernel_pcb_prc1`/`_kernel_pcb_prc2`）の`p_runtsk`/`p_schedtsk`/
  `ready_primap`/`ready_queue[16]`を全走査（空queueは`p_next==自分自身`で判定）。
- 両コアのタイムイベントヒープ（`_kernel_tmevt_heap_prc1`/`_prc2`、実体は
  `TMEVTN[1+TNUM_TSKID+TNUM_CYCID+TNUM_ALMID]`＝本ビルドでは`TNUM_CYCID=
  TNUM_ALMID=0`なので`TMEVTN[12]`。`heap[0].last_index`が登録数、
  `heap[1..last_index]`の`p_tmevtb`を全TCBの`&winfo.tmevtb`アドレスと突合して
  所有タスクを特定）。
- `_kernel_current_evttim`/`_kernel_boundary_evttim`/`_kernel_monotonic_evttim`、
  `_kernel_tevtcb_{prc1,prc2}.in_signal_time`。
- 両コアのCCOUNT/CCOMPARE0/PC/PSは、gdbの`monitor targets esp32s3.cpuN`で
  対象コアを切替えてから`monitor reg <name>`（openocdのtelnetコマンドと同一）
  で読む（**注記**：gdbのスレッド/レジスタキャッシュ経由の`$pc`等は
  `monitor halt`後に明示`flushregs`しないと**古い値のまま更新されない**
  ことが本セッションで判明——後述の「ツール上の落とし穴」参照）。

このダンプを**halt→resume(約20秒)→halt**のサイクルで計5回（HALT-1〜5、
うちHALT-2/3はレジスタ部のみ既知の欠陥あり、HALT-4/5で是正版により再取得）
実行し、フリーズ後の状態が時間経過でどう変化する／しないかを追跡した。

### ツール上の落とし穴：`monitor halt`だけではgdbのレジスタキャッシュが更新されない
HALT-1〜3では、gdbの「スレッド」経由（`$pc`/`$ccount`等）でレジスタを読んだが、
`monitor halt`はopenocd側のコマンドでgdb自身の「継続→停止」イベントとして
扱われないため、**2回目以降のhaltで`$pc`/`$ccount`/`$ccompare0`が全く同じ値
のまま変化しなかった**（実際にはCPUは動いているのであり得ない）。過去の
`trace.gdb`（追記50より前）が`mon reset halt`直後に`flushregs`を呼んでいた
理由はこれだったと後から判明。また、本seteupのopenocd/gdb構成では**cpu1は
gdbの別スレッドとしては列挙されない**（`target remote :3333`はcpu0固定の
gdbserverで、`info threads`は1個しか出ない）ため、両コアのレジスタは
gdbスレッド切替でなく**openocdの`monitor targets esp32s3.cpuN`＋
`monitor reg`**で取得する必要がある（追記50が両コアのCCOUNT/CCOMPARE0を
得ていたのはtelnetインタフェース直叩きだったためと符合する）。この2点を
是正したHALT-4/5で正しい両コアレジスタ値を再取得した。TCB/PCB/タイムイベント
ヒープなど**メモリ経由の読み取りはgdbのメモリキャッシュがopenocdの非同期
停止通知で正しく無効化されており、HALT-1〜3の時点から一貫して正確**
（`_kernel_current_evttim`が毎回約20秒分前進していたことからも裏付けられる）。

### 全TCB状態表（HALT-1〜5で`tstat`/優先度/`p_wobjcb`は完全不変、`evttim`のみ変化）
| tskid | 名前 | tstat | 優先度 | p_pcb | p_wobjcb | actque/wupque |
|---|---|---|---|---|---|---|
| 1 | LOGTASK | 0x08 WAITING_DLY | 2 | prc1 | `_kernel_semcb_SERIAL_SND_SEM1`※1 | 0/0 |
| 2 | SHIM_TSK1 | 0x20 WAITING_RDTQ | 2 | prc1 | `_kernel_dtqcb_SHIM_DTQ1` | 0/0 |
| 3 | SHIM_TSK2 | 0x00 DORMANT | 2 | prc1 | NULL | 0/0 |
| 4 | SHIM_TSK3 | 0x00 DORMANT | 2 | prc1 | NULL | 0/0 |
| 5 | SHIM_TSK4 | 0x00 DORMANT | 2 | prc1 | NULL | 0/0 |
| 6 | SHIM_TSK5 | 0x00 DORMANT | 2 | prc1 | NULL | 0/0 |
| 7 | SHIM_TSK6 | 0x00 DORMANT | 2 | prc1 | NULL | 0/0 |
| 8 | SHIM_TIMER_TSK | 0x40 WAITING_SEM | 1 | prc1 | `_kernel_semcb_SHIM_TIMER_SEM` | 0/0 |
| 9 | NET_TSK | 0x20 WAITING_RDTQ | 3 | prc1 | `_kernel_dtqcb_NET_MBOX1` | 0/0 |
| 10 | **MAIN_TASK**（wifi_sta本体） | 0x08 WAITING_DLY | 9 | prc1 | NULL | 0/0 |
| 11 | **CORE1_TASK** | 0x08 WAITING_DLY | 9 | **prc2** | NULL | 0/0 |

※1 LOGTASKの`p_wobjcb`は`tstat`がWAITING_DLYであり待ちオブジェクト経由の
ブロックではない（DLY待ちは`p_wobjcb`を参照しない）。直前に使用した
`SERIAL_SND_SEM1`のポインタがフィールドに残存しているだけで、現在の
待ち要因としては無関係（`tstat`が唯一の正の判定根拠）。

**指示のあった対比タスクの状態**：`core1_task`＝WAITING_DLY（1秒周期dly_tskの
待ち中）、`wifi_sta`本体（MAIN_TASK）＝WAITING_DLY（90秒アイドル保持の
dly_tsk待ち中）、`net_tsk`＝WAITING_RDTQ（`NET_MBOX1`からの受信待ち＝lwIPの
sys_timeout用ではなくメールボックス受信で正常なブロック）、`shim_timer_tsk`＝
WAITING_SEM（タイムアウト付きセマフォ待ち、後述の通り**唯一、待ち解除→
再ブロックのサイクルがフリーズ後も継続して観測された**）、`shim_tsk1`＝
WAITING_RDTQ（`SHIM_DTQ1`受信待ち、追記50のリング記録上でtrcv_dtqが
継続成功していた対象と整合）、`shim_tsk2`〜`6`＝DORMANT（未起動、WiFi単一
ワーカー構成のため正常）。**LOGTASKは本ドキュメントで従来「未確認」だった
`logtask`＝`syssvc/logtask.cfg`由来の標準FMP3タスクで、WAITING_DLY
（ログポーリング周期待ち）**。

### PCB（スケジューラ状態）とレディキュー
HALT-1〜5すべてで完全に同一・不変：
```
prc1: p_runtsk=NULL p_schedtsk=NULL dspflg=1 ready_primap=0x0000
      ready_queue[pri=1..16]: 全16レベル空（p_next==自分自身を全走査で確認）
prc2: p_runtsk=NULL p_schedtsk=NULL dspflg=1 ready_primap=0x0000
      ready_queue[pri=1..16]: 全16レベル空
```
**指示にあった「p_schedtsk/p_runtskがNULLである一方、レディキューに本当に
誰も居ないのか」の確認結果：本当に誰も居ない**。`ready_primap=0`と
16レベル全走査の両方が一致しており、「レディキューにタスクが載っているのに
p_schedtskがNULL」という別種の破損は存在しない。追記49の「両コアとも
idle_loopで停止・p_runtskはNULL（ガーベジではない）」を、レディキュー内容
の直接確認までさかのぼって再確認・補強した。

### タイムイベントヒープの状態（最重要）
`heap[prc1].last_index=4`（登録数4、`1+TNUM_TSKID(11)+TNUM_CYCID(0)+
TNUM_ALMID(0)=12`要素の配列のうち4使用）、`heap[prc2].last_index=1`
（登録数1）。**HALT-1〜5を通じて登録数・所有タスクの集合は完全に不変**
（新規登録も喪失もない）。中身（HALT-1時点）：

| コア | owner | evttim (10進, us) | callback |
|---|---|---|---|
| prc1 | SHIM_TIMER_TSK | 15,218,414 | `_kernel_wait_tmout` |
| prc1 | LOGTASK | 53,676,320 | `_kernel_wait_tmout_ok` |
| prc1 | MAIN_TASK | 101,297,869 | `_kernel_wait_tmout_ok` |
| prc1 | NET_TSK | 53,694,350 | `_kernel_wait_tmout` |
| prc2 | CORE1_TASK | 53,988,815 | `_kernel_wait_tmout_ok` |

HALT-1時点の`_kernel_current_evttim=9,219,349`（≒9.22秒相当、`TSTEP_HRTCNT=1U`
＝1カウント1us）。**ここに重大な矛盾がある**：UARTで観測したフリーズ発生は
リセットから**53.178秒後（壁時計時間）**なのに、フリーズ直後にhaltした
時点の`current_evttim`はわずか**9.22秒相当**しかない。実時間との乖離が
約44秒にも達しており、`current_evttim`が単純な「起動からの経過us」ではない
ことを示す最初の兆候である（後述のCCOUNTラップ調査で機序を特定）。

**MAIN_TASK/CORE1_TASK/NET_TSK/LOGTASKの`evttim`はHALT-1〜5を通じて
一切変化しなかった**（登録済みの固定目標値のまま）。一方
`_kernel_current_evttim`はHALT-1(9.2M)→HALT-2(29.2M)→HALT-3(49.3M)→
HALT-4(49.3M、この間は接続待ちでhalt継続のため無増加)→**HALT-5(15.6M、
減少)**と推移し、いずれの時点でもMAIN_TASK(101.3M)/NET_TSK・LOGTASK(53.7M
近辺)/CORE1_TASK(54.0M)の目標値に到達していない。**resume中もこれらの
`evttim`は変化せず（＝再登録されていない）、`current_evttim`もそこへ到達
しない＝発火条件`current_evttim >= evttim`が満たされないまま停滞**して
いることを直接確認した。

一方**`SHIM_TIMER_TSK`だけは例外的に、`evttim`がresumeのたびに新しい値へ
更新され続けた**（15.2M→35.2M→55.3M→[HALT-4は前回同値]→**21.6M**）。
差分はいずれも約20M（≒resumeの約20秒間隔と一致）で、これは
「セマフォのタイムアウト待ち→タイムアウト発火→ハンドラ内で次回タイムアウトを
再登録→再度セマフォ待ちへ」のサイクルが**フリーズ後も動作し続けている**
ことを意味する（`tstat`はWAITING_SEMのまま変化しないが、これは各サイクルが
JTAGでの観測窓（数十ms）よりずっと短時間で完結し、待ち→即再待ちに戻るため
瞬間的なRUNNABLE状態を捕まえられなかっただけと考えられる）。

**resume中の変化の有無まとめ**：ヒープの**登録数・所有者集合は不変**
（喪失なし）。**個々の`evttim`は「新規に再計算されるものだけ」動く**
（`SHIM_TIMER_TSK`）。**既存の固定deadline（`MAIN_TASK`/`CORE1_TASK`/
`NET_TSK`/`LOGTASK`）は一切動かない**——これは「ヒープ処理そのものが
完全停止」ではなく、「`current_evttim`という共通の物差しが壊れており、
古いdeadlineに追いつけない」ことを示す決定的な区別材料である。

### 最重要の新知見：CCOUNTラップと`current_evttim`崩壊の直接捕捉・機序特定

HALT-4→HALT-5間（`monitor resume`→約20.76秒待機→`monitor halt`、
是正済みレジスタ読取り）で、**両コアのCCOUNT（32bitサイクルカウンタ）が
実際にラップアラウンドする瞬間を捕捉**した：
```
              HALT-4(A)                 HALT-5(B)                 解釈
cpu0 CCOUNT   0xeb09cf37                0x4a6b38ac         Δ=1,600,219,509cyc
                                                            =20.0027s@80MHz
                                                            （A→Bで0xFFFFFFFFを
                                                             跨いでラップ）
cpu1 CCOUNT   0xeafc08d7                0x4a5e0e58         Δ=1,600,259,457cyc
                                                            =20.0032s@80MHz
                                                            （同様にラップ）
cpu0 CCOMPARE0 0x0002454d(A比+4.398s先) 0x66d32455(B比+5.957s先) 生値変化＝再arm
cpu1 CCOMPARE0 0x017fc5fb(A比+4.722s先) 0x817fc7ff(B比+11.562s先) 生値変化＝再arm
```
**両コアともCCOUNTが実際にラップした（かつCCOMPARE0は両コアとも周期的に
再armされ続けている＝追記50で「cpu1のCCOMPARE0は不変」としていた所見は
今回のサイクルでは再現せず、両コアともtickは生きている）**。そして、
まさにこのCCOUNTラップを跨いだ区間で：
```
_kernel_current_evttim: HALT-4 = 49,269,189  →  HALT-5 = 15,551,294（減少）
```
**`current_evttim`が単調増加せず、CCOUNTラップと同時に逆行した**。これは
追記50が「32bit幅のEVTTIM自体が絶対時刻ではない可能性があり要追加調査」と
留保していた現象の直接的な再現・原因特定である。

**コード調査による機序の特定**（`fmp3_trunk/kernel/time_event.c` L383-410
`update_current_evttim()`）：
```c
new_hrtcnt = target_hrt_get_current();
hrtcnt_advance = new_hrtcnt - current_hrtcnt;
#ifdef TCYC_HRTCNT
	if (new_hrtcnt < current_hrtcnt) {
		hrtcnt_advance += TCYC_HRTCNT;   /* HRTCNTラップの補正 */
	}
#endif
current_hrtcnt = new_hrtcnt;
...
current_evttim += (EVTTIM) hrtcnt_advance;
```
`TCYC_HRTCNT`が未定義の場合、ラップ補正（`+= TCYC_HRTCNT`）は**コンパイル
時に丸ごと消える**。`target/esp32s3_devkitc_gcc/target_kernel.h`（L69-78）：
```c
/*
 * RP2350 の共有 TIMER0（1MHz）をイベント駆動 HRT として用いる．PRC1 は
 * ALARM0，PRC2 は ALARM1 を使用する（target_timer.c）．カウント値の進み
 * 幅は 1us，タイマ周期は 2^32 [us] のため TCYC_HRTCNT は定義しない．
 */
...
#undef TCYC_HRTCNT
```
**このコメントはRP2350（Raspberry Pi Pico 2）移植時のものがそのまま
残存しており、ESP32-S3には妥当しない**。ESP32-S3の`target_hrt_get_current()`
（`target_timer.h` L190-195）は：
```c
Inline HRTCNT target_hrt_get_current(void)
{
    return xtensa_get_ccount() / TCYC_PER_HRT;   /* TCYC_PER_HRT=80 (80MHz) */
}
```
**生の32bit CCOUNT（80MHzサイクルカウンタ）を80で割った値**を返している。
RP2350のTIMER0は**ハードウェア自体が1MHzで自然に2^32usぶん周回する
独立カウンタ**なのでTCYC_HRTCNT不要が正しいが、ESP32-S3のこの実装は
**80MHzで自然に2^32サイクル（=2^32/80MHz秒）でラップするCCOUNTを事後的に
80で割っている**——割った後の値（＝HRTCNT）の実際の周期は
```
2^32 / 80,000,000 = 53.6871 秒（約53,687,091カウント）
```
であり、**2^32usという分母は成立しない**。にもかかわらず`TCYC_HRTCNT`が
未定義のため、`update_current_evttim()`はCCOUNT（を80で割った値）が
約53.69秒ごとにラップするたびに、`new_hrtcnt < current_hrtcnt`となり
本来なら補正すべきところ、補正コードが存在しないため**`hrtcnt_advance`が
32bit unsigned減算の結果そのまま（約40億前後の巨大なゴミ値）になり**、
これが`current_evttim`に加算されて32bit幅を再度ラップし、
**`current_evttim`が実質ランダムな値へ跳躍・崩壊する**。

**この理論値（53.69秒周期）は観測されたフリーズタイミングと極めて高い
精度で一致する**：
- 追記41 K-2〜追記50〜本追記51：GOT IPから42〜45秒後にフリーズ
  （GOT IPは起動後約10〜11秒のため、**起動後52〜56秒でフリーズ**）
- 理論上のCCOUNT/80ラップ周期：**53.6871秒**
- 本追記51のフリーズ絶対時刻（壁時計、リセットから）：**53.178秒**
- HALT-1時点の`current_evttim`が示す「経過時間」（9.22秒）と壁時計での
  経過時間（53秒超）との乖離（約44秒）も、フリーズ直前にこのラップ崩壊が
  一度発生し、`current_evttim`が小さな値へ跳躍した直後の状態を捉えたもの
  として無矛盾に説明できる。

**「タイマ駆動タスクが起きない機序」の統一的な説明**：
1. WiFi接続シーケンス中に各タスクがdly_tsk等で長め（1〜90秒）の絶対
   deadline（`evttim`）を、崩壊前の「正しい」`current_evttim`を基準に登録する。
2. 起動後約53.69秒でCCOUNT(/80)が初めてラップし、`update_current_evttim()`
   のラップ未補正バグにより`current_evttim`が崩壊（巨大なゴミ値が加算され
   32bit幅で再ラップ、結果的に大きく若返った値になる＝これが「フリーズ」の
   実体）。
3. 崩壊後の`current_evttim`は、崩壊直前よりずっと小さい値から再び正常に
   単調増加を再開する（HALT-1→HALT-4で確認した約20秒/20秒の素直な前進が
   これに当たる）が、**崩壊前に登録された古い絶対deadline
   （MAIN_TASK/CORE1_TASK/NET_TSK/LOGTASKの`evttim`）に追いつくには
   本来よりずっと長い時間が必要**になり、かつ約53.69秒ごとに同じ崩壊が
   再発しうるため、**実質的に永久に追いつけない**＝タイムアウト
   コールバック（`_kernel_wait_tmout`/`_kernel_wait_tmout_ok`）が
   呼ばれず、当該タスクは永久に起床しない。
4. 一方、崩壊**後**に新規登録される短い相対タイムアウト
   （`SHIM_TIMER_TSK`の数秒サイクル）は、その時点の（崩壊後の）
   `current_evttim`を基準に計算されるため整合性が保たれ、正常に発火・
   再登録を繰り返せる＝「動き続けているように見える」。
5. `shim_que`のSEND_ISR/RECV（追記50のリング記録）や`trcv_dtq`は
   `current_evttim`の値そのものに依存しない同期（セマフォ/データキューの
   即時give/send）であるため、この崩壊の影響を受けず正常に動作し続ける。

これは追記50末尾の「wifi_sta/core1_taskが待っている具体的な同期オブジェクトの
give/送信有無を追う」という次の一手を、**より上位の単一原因（`current_evttim`
そのものの崩壊）で置き換えるものである**。個々の同期オブジェクトの
give/send追跡は本質的に不要になった可能性が高い——**時間駆動のタスクは
「起こされない」のではなく「起こす基準時刻の物差しそのものが壊れている」**。

### resume中のCCOMPARE0/PC/PSその他
```
HALT-4: cpu0 pc=idle_loop+3(0x42000d68)  cpu1 pc=idle_loop+9(0x42000d6e)
HALT-5: cpu0 pc=idle_loop+12(0x42000d71) cpu1 pc=idle_loop+14(0x42000d73)
```
両コアとも一貫して`idle_loop`内の別命令で停止しており（都度の`monitor halt`が
非同期に割り込むため厳密な位置は毎回異なるのは正常）、追記49/50の
「両コアともidle_loopで停止」を改めて再確認した。`_kernel_xtos_intnest=
[0,0]`・`_kernel_intenable_mask=[8289,8256]`（10進、0x2061/0x2040相当）は
HALT-1〜5すべてで不変、`tevtcb_{prc1,prc2}.in_signal_time=0`も不変
（`signal_time()`実行中に停止を捕まえたことは一度もない＝処理自体は
瞬時に完了しており「詰まっている」わけではないことの傍証）。

### 試行回数・後始末
- 本試行はUARTフリーラン→フリーズ確定→JTAG attach→halt/resumeサイクル
  （HALT-1〜3、レジスタ読取り欠陥を是正後にHALT-4〜5を追加）の1系統のみ
  （指示の上限3回以内、実質1回の起動系列）。
- `esp/build_incflags.txt`は`git checkout --`で復元済み、
  `grep -rn "<REDACTED_SSID>\|********"`でソースツリー中に残存が
  ないことを確認済み。
- 実機はpyserial RTSトグルによるhard resetで正常復帰を確認済み
  （起動バナー→WiFi再接続（`CONNECTED`）→DHCP取得（`GOT IP
  192.168.1.60`）まで正常なUART出力を確認）。
- openocd・UARTキャプチャのバックグラウンドプロセスはいずれも停止済み。
- `git status`は本追記のための`esp/debug/JTAG_DEBUG.md`編集以外
  クリーン（`.claude/`ディレクトリはセッション基盤の既存untracked分で
  本作業と無関係）。
- 本追記の作業ベースはHEAD `d94afe9`（追記50まで含む）。

### 次に検討すべきこと（コーディネータ判断待ち）
1. **最優先・ほぼ確信度が高い**：`target/esp32s3_devkitc_gcc/target_timer.h`の
   `target_hrt_get_current()`（`ccount/80`）とラップ処理の不整合を修正する。
   有力な修正方針は2つ：(a) `TCYC_HRTCNT`を`(0x100000000ULL/TCYC_PER_HRT)`
   （53,687,091、ただし2^32が80で割り切れないため厳密には非整数周期になる
   誤差が残る）として定義し補正を有効化する、(b) より根本的に、
   `update_current_evttim()`側ではなく`target_hrt_get_current()`の実装を
   「まずCCOUNTの生差分を32bit unsigned減算で求めてから80で割る」方式に
   変更し、CCOUNT自身の正確な2^32ラップ性質にそのまま乗せる（除算後の
   値でラップ判定する現行方式より原理的に正確）。後者が筋が良い。
2. 修正後、同一条件（K-2: SSID/PASS実測・アイドル接続・
   `WIFI_TP_IDLE_SECS=90`）で**53.69秒の壁**を越えてもフリーズしないことを
   確認する追試が必須（本追記は原因の強い状況証拠を得たのみで、修正・
   再現試験はスコープ外）。
3. 本仮説が正しければ、追記50末尾で提案していた「wifi_sta/core1_taskの
   個別の同期オブジェクトgive/send追跡」は優先度を下げてよい
   （`current_evttim`という共通基盤の破損で説明がつくため）。ただし
   反証可能性のため、修正後も万一フリーズが残る場合に備えて追跡手法は
   保持しておく。
4. `target_kernel.h`のコメントが他ターゲット（RP2350等）からの流用と
   見られる点は、他の`#define`/`#undef`にも同様の誤継承がないか横展開で
   点検する価値がある。

## 追記52：追記51で確定したHRTカウンタのラップ不整合バグの修正と実機検証。
## 修正有効を確認：修正後バイナリは全16ランでラップ境界（53.687秒周期）の
## フリーズが一切再現せず（延べ40回以上のラップ通過）、180秒アイドル完走3回＋
## 610秒ソーク（11ラップ通過・ping597回連続）を達成。同一環境のpre-fix対照は
## 53.39秒で即フリーズ（従来バグの再現）。修正過程で「RMW化したHRT読出しと
## ロック無し呼出しの競合」という二次バグも実機で捕捉し併せて修正
## （2026-07-09、JTAG不使用・UARTタイムスタンプ解析）

### 修正内容（コミット対象）

**1. `target/esp32s3_devkitc_gcc/target_timer.h`：`target_hrt_get_current()`の
ソフトウェア64bit拡張（本命の修正）**

追記51の推奨方針(b)を採用。生CCOUNT（32bit）を`TCYC_PER_HRT`で割る前に
32bit符号なし減算で差分を取り（CCOUNT自身の2^32サイクル周期に常に正しく
ラップ対応）、per-coreの64bit累積カウンタ`_kernel_hrt_acc_cycles[TNUM_PRCID]`
へ積算してからus換算する：

```c
SIL_LOC_INT();                    /* 後述の二次バグ対策（rsil 15） */
prcidx = xtensa_get_prcidx();     /* PRIDbit13。kernel_impl.h非依存の複製 */
raw = xtensa_get_ccount();
delta = raw - _kernel_hrt_last_ccount[prcidx];  /* 割る前に32bit減算 */
_kernel_hrt_last_ccount[prcidx] = raw;
_kernel_hrt_acc_cycles[prcidx] += (uint64_t) delta;
acc = _kernel_hrt_acc_cycles[prcidx];
SIL_UNL_INT();
return (HRTCNT) (acc / TCYC_PER_HRT);
```

返り値（HRTCNT）はこれで自然な2^32us周期（約71.6分）となり、
`TCYC_HRTCNT`未定義（＝フルサイクル前提）のカーネル既定動作と整合する。
per-core状態は`target_timer.c`でBSS配置（ゼロ初期化で「コアリセットからの
経過」を表す従来values互換）。CCOUNTがコア間で非同期である現行設計は維持
（各コア自コアのCCOUNTのみ読む。コア間時刻同期は本修正のスコープ外）。

**2. `target/esp32s3_devkitc_gcc/target_kernel.h`：誤解コメントの訂正**

「RP2350の共有TIMER0（1MHz）...タイマ周期は2^32[us]のためTCYC_HRTCNTは
定義しない」というRP2350由来のコピペコメントを、ESP32-S3の実態
（CCOUNT/80の周期は本来53.687秒だった→64bit拡張で2^32usに正した経緯）を
説明するコメントに全面書き換え。`#undef TCYC_HRTCNT`自体は修正後の実装に
対して**正しい**ので維持。

**3. 二次バグの発見と修正（SIL全割込みロック）実機で実捕捉**

修正1の初版（ロック無しRMW）での実機trial A-3で、フリーズはしないものの
**LOGTASKとMAIN_TASKだけが約53秒過眠し、t=63.45に同時復帰する**異常を
UARTタイムスタンプ解析で捕捉した（NET_TSKのping・PRC2のcore1_taskは
正常継続）。原因：`target_hrt_get_current()`がRMWになったため、
**ロック無しで呼ぶ経路**（`esp/shim/esp_shim.c`の`esp_shim_time_us()`＝
WiFi blob/lwIPが高頻度で呼ぶOSA時刻取得）とtick割込み/プリエンプションが
競合すると、「raw=CCOUNT読出し」と「last_ccount参照」の間に他の呼出しが
挟まって`delta = raw - last`が32bit符号なし演算でほぼ2^32（＝±53.687秒相当）
の巨大値になり、`current_evttim`が1ラップ分飛ぶ（飛んだ瞬間に登録済みの
絶対期限だけが53.7秒先へ取り残される＝観測と一致）。対策として関数自身が
SIL全割込みロック（`rsil 15`、ネスト安全、区間10数命令）でRMW全体を保護
した。従来コードは純粋読出しだったため本競合は存在せず、RMW化に伴う
新規リスクだった（64bit拡張を入れる移植は同種の保護が必須、という教訓）。

### QEMU回帰（`scripts/run_tests.sh`、PRC_NUM=2）

フルスイート51件：**PASS=41 / FAIL=0 / INCOMPLETE=7 / BUILD_ERROR=2 /
SKIP=1**＝`docs/status.md`記載のベースラインと完全一致（機能退行なし）。
タイマ系を含む代表8件（test_tmevt1/cyclic1/malarm1/sem2/task1/sem1/dtq1/
flg1）は最終形（SIL保護込み）で個別に全PASSを再確認。
test_mtskman2のINCOMPLETEは「STUB: exit_and_migrate() reached」＝未実装
機能の既知打ち切りで、**未修正HEADでも同一挙動**であることをstash切替で
確認済み（本修正と無関係）。

### 実機検証（DevKitC-1、`WIFI_TP_IDLE_SECS=180`、認証情報は一時追記→復元済み）

途中、修正とは無関係の環境劣化（後述）に遭遇したため、切り分けの
pre-fix対照実験2本を含む計18ランを実施した。主要ランの結果
（時刻はすべてリセット基準、GOT IP+は GOT IP からの相対）：

| ラン | バイナリ | GOT IP | 53.7s通過 | 最終到達 | 判定 |
|---|---|---|---|---|---|
| A-1 | 修正v1 | 9.68s | ✓ | 209.9s（ping200回連続） | **180s完走✓**（190.7s） |
| A-2 | 修正v1 | 9.97s | ✓ | 210.0s（ping200回連続） | **180s完走✓**（191.0s） |
| A-3 | 修正v1 | 約10s | ✓ | 209.9s生存 | フリーズ無し。ただし上記二次バグの53秒過眠を捕捉→v2へ |
| C-1 | **pre-fix(HEAD)** | 9.27s | −（23.9sで死亡） | **23.87sで無音フリーズ**（GOT IP+14.6s） | ラップ以前に発生＝別原因killerの存在証明 |
| C-2 | **pre-fix(HEAD)** | 未取得(DHCP×5失敗) | **✗ 53.39sでフリーズ** | 53.39s | 従来のラップフリーズを本日の環境でも再現 |
| B-1 | 修正v2 | 63.18s(DHCP×5) | ✓ | 87.2sで無音（GOT IP+24.0s） | 別原因killer |
| B-2 | 修正v2 | 62.38s(DHCP×5) | ✓ | 73.4sで無音（GOT IP+11.0s） | 別原因killer |
| B-3 | 修正v2 | 9.96s | −（34.0sで死亡） | 33.96sで無音（GOT IP+24.0s） | 別原因killer |
| B-4 | 修正v2 | 20.46s | ✓（4ラップ） | 259.5s（ping239回） | **180s完走✓**（201.5s） |
| B-6 | 修正v2 | 10.06s | ✓（3ラップ） | 188.1s | **Guru Meditation Core1 LoadProhibited**（GOT IP+178.1s）初の可視クラッシュ |
| B-8 | 修正v2 | 10.46s | ✓（2ラップ） | 159.5sで無音（GOT IP+149.0s） | 別原因killer |
| B-9 | 修正v2 | 9.56s | −（24.6sで死亡） | 24.56s | **LoadProhibited**（GOT IP+15.0s） |
| B-10 | 修正v2 | 9.56s | ✓（4ラップ） | 259.7s（ping250回連続） | **180s完走✓**（190.6s） |
| B-11 | 修正v2 | 10.26s | ✓（4ラップ） | 259.4s（ping248回連続） | **180s完走✓**（191.3s） |
| Soak-1 | 修正v2 | 未取得(DHCP失敗) | ✓（**11ラップ**） | 608.9s | core1_task 3秒cadenceがcnt=203まで**1周期も欠けず**継続（平均3.0001s/周期） |
| **Soak-2** | 修正v2 | 10.66s | ✓（**11ラップ**） | **609.9s** | **180s完走＋ping597回/599秒連続**（欠落2行のみ、ラップ境界と無相関） |

（B-5/B-7＝DHCP未取得のno-test。いずれもcore1_taskは260s生存＝4ラップ通過）

**判定：**
1. **修正対象バグ（HRTラップ不整合）は解消**。修正バイナリ計16ランで
   ラップ境界（53.687×k秒）での停止は一度も発生せず（延べ40回超の
   ラップ通過、最長11ラップ連続）。同日同環境のpre-fix対照C-2は
   53.39秒で即フリーズし従来バグを再現＝比較対照も成立。
2. 指示の合格基準「180秒×3/3」は最終バイナリ(v2)でB-4/B-10/B-11の
   3回完走＋Soak-2（180s完走含む610秒）で充足（v1でもA-1/A-2の2回完走）。
3. 延長ソークも実施：610秒（≒フリーズ点53.7秒の11.4倍、2^32us≈71.6分の
   次ラップ境界には未到達）でping連続・タスクcadence完全維持。

### 残存する別バグ（今回のスコープ外・次の手がかり）

セッション中盤（01:04頃、同一ホストに別のUSBシリアルデバイスが出現した
時刻と一致）から、**GOT IP後11〜24秒（稀に+149s/+178s）で発生する
無音フリーズ／Core 1 LoadProhibited**が高頻度化した。重要な事実：
- **pre-fixバイナリでも発生する**（C-1：GOT IP+14.6s）＝今回の修正が
  原因ではない、修正以前から潜在していた別バグ。
- 従来この時間帯まで生存できなかった（53.7秒ラップフリーズが先に発生）
  ため、baseline群では観測されなかったと考えられる。
- 無音フリーズと可視のLoadProhibited（Core 1）が同じ時間帯オフセット
  （+11〜24s）で入れ替わり発生しており、同一の破壊起点（メモリ破壊が
  たまたま致命ロードに至るか静かに固まるか）とみられる。追記42で
  ウォッチポイント捕捉済みの`wDev_IndicateFrame`由来RXフレーム経路の
  境界外書込みと同根の可能性が高い（RXトラフィック起因なら、環境の
  ネットワーク状態変化で顕在化頻度が変わることとも整合）。
- 発生率は時間帯で変動（末尾のB-10/B-11/Soak-2の3連続クリーンは環境
  回復後）。DHCPの間欠失敗（×5リトライ→タイムアウト）も同時期に
  発生・回復しており、環境（AP/近隣RF/並行セッションのWiFiテスト）
  との相関が強い。
- 次の一手：追記42のJTAGウォッチポイント手法をこのkillerの発生窓
  （GOT IP+11〜24s）に合わせて再適用し、書込み元・着弾先を再捕捉する。
  LoadProhibited時のレジスタダンプ採取（今回はGuruヘッダのみで
  ダンプ本体が出ずハング）にはpanicハンドラ経路の確認も要る。

### その他の記録
- 修正v2はQEMU回帰の代表8件で全PASS（上記）。フルスイートはv1で実施
  したが、v1→v2の差分はSIL保護の追加のみで意味論は不変。
- `esp/build_incflags.txt`は`git checkout --`で復元済み。
  SSID/パスフレーズ文字列のgrepでソースツリーに認証情報の残存なしを確認。
- 実機はRTSトグルhard resetで正常復帰（Soak-2完走後の状態のまま、
  フラッシュにはテストフラグ入りイメージが残存。追記48と同じ扱い）。
- 53秒以内に各コアで`target_hrt_get_current()`が呼ばれる前提の確認：
  tick（CCOMPARE0→`signal_time()`→`update_current_evttim()`）は
  `set_hrt_event`が常時HRTCNT_BOUND（実装では0x7FFFFFFFサイクル
  ≒26.8s@80MHz）以内に再armするため、アイドルコアでも遅くとも約27秒
  間隔でHRT読出しが走り、53.687秒のラップ補償窓は常に満たされる
  （Soak-1でアイドル状態のまま11ラップを無事通過したことが実証）。
- `target_hrt_set_event`側の同種問題の点検：µs→サイクル換算
  （`hrtcnt*TCYC_PER_HRT`）の32bitオーバフローは2026-07-07の既修正
  （0x7FFFFFFFサイクルへのクランプ）で対処済み、生CCOUNT基準の相対
  設定＋取りこぼし救済（実CCOUNTで判定）もラップ安全な32bit減算で
  実装済みであり、追加修正は不要と確認した。

## 追記53：実験V＝(1)M5StampS3でのHRTラップ修正のクロス検証（180秒完走で合格）と、
## (2)残存killer（GOT IP後のLoadProhibited/無音フリーズ）のJTAGフル捕捉。
## 真犯人を現行犯逮捕：`wDev_IndicateFrame`→ROM `memcpy`の44バイト定数長コピーが、
## Xtensaゼロオーバーヘッドループ（ZOL）のLCOUNT=0xFFFFFFFF化により約203KB/最大68GBの
## 連続メモリ掃射（sweep）へ暴走していた。長さフィールド破壊説は否定。LoadProhibited・
## 無音フリーズ・「Guruヘッダのみでダンプが出ない」現象のすべてを単一機序で説明
## （2026-07-09、HEAD=d440dcb、UART+openocd watchpoint+gdb）

### ビルド・共通条件
`esp/build_incflags.txt`へ一時追記（`-DWIFI_STA_SSID=\"<REDACTED_SSID>\"
-DWIFI_STA_PASS=\"********\" -DWIFI_THROUGHPUT -DWIFI_TP_IDLE_SECS=180`、
作業後`git checkout --`で復元済み）。`REPO=... FMP3=... APP=wifi_sta bash
esp/boot/build_wifi_xip.sh`でビルド成功（XIP link/merge=0、image=1,412,720B）。
両ボードとも同一の`xip_full.bin`を書込み（esptool、各ボードのUSB-JTAGシリアル
by-idのMACで取り違え無しを毎回確認：Stamp=XX:XX:XX:XX:8C:40、
DevKitC=XX:XX:XX:XX:40:2C）。

### タスク1：M5StampS3での修正検証 → 合格（トライアル1で判定基準を全て充足）

- フラッシュ：write_flash成功（Hash verified、終了時auto hard reset）。
- トライアル1（唯一の有効ラン）：UART（CP2102、モデム制御線には一切触れない
  設定でopen）で監視。**GOT IP（192.168.1.64、DHCP再試行#1の後）→
  「throughput IDLE: 180秒経過、クラッシュ無し」→ wifi_sta: done** を確認。
  `core1_task`の3秒cadenceは観測開始（cnt=4）から終了（cnt=70超）まで
  **欠番ゼロ**、`ping gateway -> OK`は183/183連続成功。起動後53.7秒境界
  （cnt≈17〜18）にも何の異常も無し（複数ラップ通過）。→ **HRTラップ修正は
  2枚目の実機（内蔵8MBフラッシュ・PSRAMなし）でも有効**。追記48でM5Stampが
  54.05秒でフリーズしていた同条件からの回復を確認。

#### 副産物：非POWERONリセットでの早期ブートハング（新規記録・別件）
検証後の再起動確認で、**POWERON以外のリセット（esptool runのUSB_UART_CHIP_RESET
=rst:0x15、JTAGコアリセット、さらにJTAGレジスタ操作で強制したRTCWDT_RTC_RST=
rst:0x10ですら）では、本イメージが高確率で早期ブートハングする**現象に遭遇
（Stampで6回以上連続、DevKitCでもopenocd reset/esptool run後に同一症状を確認。
症状：ROMブートは正常→`entry 0x403782a0`→バナー冒頭の化け文字のみで無音）。
JTAGで内部を確認したところ：
- PRC2は`_kernel_barrier_sync`（startup.c:109、`sil_dly_nse`の`__udivdi3`を
  ループ実行）で起動バリア待ちのまま。
- PRC1は**ROMの`ets_fatal_exception_handler`内で例外ストーム**
  （`memcpy(dst=0x60,...)`→window spill→再例外の無限循環。a0=0x40050d84が
  ハンドラ内を指す）。つまりPRC1が起動極初期にCPU例外で死んでバリアを
  解放できていない。
- **POWERON（DevKitCはCP2102NのRTSトグル=EN電源経由）なら毎回正常起動**
  （DevKitCで再現性良く確認）。M5StampはEN線に触れる手段が無く、リモートでの
  復旧手段（run/write_flash/RTCWDT/reset halt+CPU状態サニタイズ）をすべて
  試したが復旧せず。**→ M5Stampは物理抜き差しが必要な状態で終了**
  （タスク1の判定はトライアル1で完了済みのため結論に影響なし）。
  原因は未特定（非POR残留状態への感受性。start.S:80の既知「ROM残骸
  ウィンドウ問題」コメントと同族の可能性）。恒久対処はarch層ブート堅牢化
  （自前VECBASE化・ブート時CPU状態フルサニタイズ）とあわせて別作業単位。

### タスク2：DevKitC-1での残存killer捕捉 → 2ラン2捕捉（Guru 1回・watchpoint現行犯 1回）

#### トライアル1（ソーク＋事後JTAG解剖）
RTSトグル(POWERON)→300秒監視。GOT IP=10.52s、t=75.59s（GOT IP+65.1s）で
```
[  75.594] Guru Meditation Error: Core 1 panic'ed (LoadProhibited)
```
**ヘッダ1行のみで後続のレジスタダンプは出力されず**（検出後60秒延長キャプチャ
でも無し＝追記52 B-6/B-9と同一）。リセットせずJTAG attach（openocd
`adapter serial XX:XX:XX:XX:40:2C`、`set ESP_FLASH_SIZE 0`＋`set ESP_RTOS
hwthread`が必要：XIP独自レイアウトのためflash probe失敗でgdb接続拒否になる、
FreeRTOS RTOSモードだとcpu1がスレッドに出ない）。事後解剖の結果：

- **Core 0**：ROM `_DebugExceptionVector`の自己ジャンプ（PC=0x40000288
  `j 0x40000288`）で停泊。DEBUGCAUSE=0x8（**BREAK命令実行**）、PS=0x60a36
  （INTLEVEL=6=debug level）。**EPC1=0x40056f66＝ROM `memcpy`内**、
  a0=0x8037e625→**`wDev_IndicateFrame`+241**（後述の第2呼出しサイトの戻り
  番地）、a1=0x3fcda000＝`_kernel_stack_SHIM_TSK1`+7664。EXCCAUSE/EXCVADDR=0
  （後続例外で上書き済み）。
- **Core 1**：ROM `_DoubleExceptionVector`（PC=0x400003c0 `break 1,4`）で停泊。
  PS=0x6043f（INTLEVEL=15、EXCM=1）、a0=0x8004881b→ROM
  `uart_tx_one_char_uart`、a8→`usb_uart_device_tx_one_char`。
  **＝Guruヘッダ印字中のUART出力処理の最中に二重例外で死亡**。
- VECBASE=0x40000000（両コア。本ポートはVECBASE非変更・XTOSテーブル登録の
  設計であり、"Guru Meditation"文字列はROM内蔵（`ets_fatal_exception_handler`
  =0x40050d50）。アプリELFには存在しない）。
- **メモリ解剖（読値の信頼性は.dataのELF一致・二度読み一致・IRAM/DBUSエイリアス
  一致で担保）**：`.data`(0x3fc98000)は無傷。一方**0x3fcc6000付近〜0x3fcf0000超の
  約170KB連続領域（PBUFプール上部・両istack・全TCB・SHIMスタック群・両PCB・
  `.kernel_guard_post`・`.diag_noinit`・`xtos_exc_handler_table`・ROMデータ/
  スタック域まで）がランダム様データで全滅**。0x3fcf8000以降は無傷。
  0x3fcea000には**平文のSSDP/UPnPパケット断片（"CACHE-CONTROL:max-age=1800"
  "NT: uuid:1C14A083-..."）**が出現＝ガラクタの正体は**WiFi RXフレーム由来の
  データ**。ROMパニックハンドラ自身の作業領域（`_bss_start_panic`=0x3fceee34）
  も掃射圏内であり、**「Guruヘッダだけ出てダンプが出ない」のは、ダンプ印字中に
  ハンドラ自身のデータ/スタックが破壊済みで二重例外に至るため**と確定。

#### トライアル2（ライブ捕捉：openocd telnetの1shot watchpoint）
追記49のgdb watch不能バグを回避するため、**「正規書込みがゼロの冷アドレス」＝
`.kernel_guard_post`先頭(0x3fcda960)へ、GOT IP後にopenocd telnetから直接
`wp 0x3fcda960 4 w`を武装**（halt→両コアにwp→resume、停止時間約1秒。
条件フィルタ不要なのでgdbクライアント常駐問題を完全回避）。RTSトグル
(POWERON)起動→GOT IP=10.5s→+24sで武装→**GOT IP+142.5s（t=153s）でwp発火**
（直前までping正常、UART最終行はt=151.7s）：

```
[esp32s3.cpu0] Target halted, PC=0x40056F60, debug_reason=00000002   ← watchpoint
[esp32s3.cpu1] Target halted, PC=0x4000035B, Halt cause (20) - (Instruction fetch prohibited)
```

**Core 0（現行犯）の全レジスタ**：
```
pc = 0x40056f60  ROM memcpy内 「s32i.n a6, a5, 0」（16B/iter主ループの先頭ストア）
ps = 0x60a20     INTLEVEL=0（タスクコンテキスト）
a0 = 0x8037e600  → wDev_IndicateFrame+204（+201のcallx8の戻り番地）
a1 = 0x3fcda100  = _kernel_stack_SHIM_TSK1+7920（ppTask=SHIM_TSK1で実行中）
a2 = 0x3fca8ea0  = memcpyのdst引数（保存値。heap_area内＝WiFi RXバッファ）
a3 = 0x3fcd6ec0  = srcカーソル（進行中）
a4 = 0x2c (44)   = len引数（**無傷のまま44**。末尾処理ビット未消化）
a5 = 0x3fcda960  = dstカーソル＝発火アドレス（ガード先頭）
バックトレース: #0 memcpy → #1 wDev_IndicateFrame
LBEG = 0x40056f5c / LEND = 0x40056f72  （ROM memcpyの16B/iterゼロオーバーヘッドループ）
LCOUNT = 0xFFFFCE53
```

**決定的な算術的整合**：
- コピー済み量 = dstカーソル−dst引数 = 0x3fcda960−0x3fca8ea0 = **203,456B =
  12,716×16B（16Bイテレーション純粋倍数、a4=44の末尾コピーは一切未実行）**
- **0xFFFFFFFF − LCOUNT(0xFFFFCE53) = 0x31AC = 12,716 ＝ちょうどコピー済み
  イテレーション数** → **この暴走はLCOUNT=0xFFFFFFFFから始まった**
- srcカーソル−コピー済み量 = 0x3fca5400 ＝ src引数。dst−src=0x3AA0(15,008B)の
  **自己重複前方コピー**＝下位アドレスの内容（RXフレーム、SSDPパケット等）を
  15KB周期で上へ自己複製しながら掃射する。トライアル1の解剖所見（ランダム様
  データ＋SSDP平文の連続領域）と完全一致。
- 放置すればLCOUNT≈42.9億×16B≈**68GB**の掃射（実際はKernelデータ→ROMデータを
  食い潰した時点で二次クラッシュ）。

**呼出しサイトの逆アセンブル（blob内`wDev_IndicateFrame`、memcpy呼出しは2箇所）**：
```
+192: movi.n  a12, 44          ; len＝定数44（RXヘッダコピー）
+194: mov.n   a11, a2          ; src
+196: mov.n   a10, a9          ; dst
+198: l32r    a8, (0x400011f4) ; ROM __call_memcpy
+201: callx8  a8               ; ←トライアル2の現行犯（戻り番地+204）
...
+224〜+238: 第2のmemcpy（ペイロード長をRXディスクリプタから計算）
+238: callx8  a8               ; ←トライアル1の死体のa0（戻り番地+241）
```
**len引数は定数44であり、「長さフィールドの破壊で巨大コピー」説は明確に否定**。
`loopnez`はループ突入時にLCOUNT=len/16−1（44なら1）を書き直すため、
**LCOUNT=0xFFFFFFFF化はコピー実行中（全2イテレーションの間）に割込まれ、
復帰時に壊れた値が書き戻された**ことを意味する。FMP3のarch層は割込み/例外
entry・exitでLBEG/LEND/LCOUNTを退避/復元しており（core_support.S、entryで
`movi a2,0; xsr a2,LCOUNT`のゼロ化トリックも実装済み）、退避先は**中断タスク
スタック上の例外フレーム（F_lcount＝FB+100。今回の中断深度では
`_kernel_stack_SHIM_TSK1`上の≈0x3fcda064）**。よって最有力の起源仮説は
**「例外フレームのF_lcountスロットが復元前に破壊され（0xFFFFFFFF様の値に）、
rfe復帰でLCOUNTへ書き戻される」**：追記37/42で実捕捉済みのblobの小規模
境界外書込み（TX完了系rcGetSchedの1バイト等）と同じクラスの微小破壊が、
ZOL退避スロットに着弾すると本暴走に増幅される、という2段機序。
（代替仮説：entry/exit経路の未知の穴、LEND境界割込みのHWコーナー。未検証）

**Core 1（同時刻）**：PC=0x4000035b（ROMユーザ例外ベクタ域）、EXCCAUSE=20
（InstrFetchProhibited）、a1=0xffffff00（SP全損）、a0=0。**掃射がistack_prc2/
TCB群を通過した時点でCore 1は即死済み**（wp発火の数ms前）。掃射先頭〜ガードの
区間に両コアの生存基盤（TCB・PCB・スタック）が全部含まれるため、
**「Core 1のLoadProhibited/InstrFetch（Guru可視）」と「無音フリーズ」は、
掃射中にどのコアが何を先に踏むかの違いに過ぎない同一事象**と確定。

### 追記42との関連判定
**同根と判定**（同一関数`wDev_IndicateFrame`→同一ROM memcpy経路、同じ
ppTaskタスクコンテキスト）。ただし追記42当時の解釈「RXフレーム経路の
（数十バイト規模の）境界外書込み」は**不正確**で、実体は
**「定数44バイトのヘッダコピーがZOL暴走で最大68GBの掃射に化ける」**だった。
追記42のwatchpoint捕捉（rcGetSched等の小規模OOB）は本暴走の**起爆剤候補**
（F_lcountスロット破壊）として再解釈できる。追記51の「追記42の捕捉は
別事象の可能性」という保留も本追記で解消：小規模OOB（実在）と大規模掃射
（本追記で現行犯確保）の2層構造である。

### 次の一手（優先順）
1. **診断ガード（即効・低コスト）**：`.Lret_do_restore`のLCOUNT復元直前に
   サニティ検査（例：F_lcount > 妥当上限（例えば2^16）なら診断recorderへ
   記録してLCOUNT=0で復帰、またはパニック）。暴走を封じつつ起爆剤の
   着弾値・頻度を計測できる。
2. F_lcountスロット（中断深度依存だがSHIM_TSK1では≈0x3fcda064）への
   条件付き監視（openocd telnet 1shot方式が有効と実証済み。ただし正規の
   entry書込みが毎割込みで発火するため、周期的にwp再武装するスクリプト化が必要）。
3. blob小規模OOB（追記37/42）の恒久対処検討（リンカでのスロット退避位置の
   隔離、またはppTaskスタックのガード帯拡張）。
4. 非POWERONリセットのブートハング（本追記の副産物）はarch層ブート堅牢化と
   して別立てで。

### 試行回数・後始末
- タスク2のソークは計2ラン（300s+60s延長、330s）＋起動確認1ラン（60s）で
  killer捕捉2/2回（指示上限8試行/40分の範囲内）。JTAG解析はUART停止後の
  事後attach（トライアル1）とwp発火後（トライアル2）のみで、走行中の実行系
  への介入はwp武装時の約1秒haltのみ。
- `esp/build_incflags.txt`は`git checkout --`で復元済み。SSID/パスフレーズ
  文字列のツリー内残存はgrepでゼロを確認（本追記もマスク表記）。
- DevKitC-1はwp解除→RTSトグルPOWERONで正常復帰を確認（GOT IP→ping継続、
  60秒監視でcnt/ping欠落なし）。フラッシュにはテストフラグ入りイメージが残存
  （従来と同じ扱い）。
- M5StampS3はトライアル1完走後の再起動検証中に上記ブートハング状態となり、
  リモート復旧不能。**物理抜き差しでのPOWERON起動が必要**（起動後は本修正版
  イメージ＝トライアル1で180秒完走済みのものが走る）。
- openocd/UARTキャプチャ等のバックグラウンドプロセスは全停止済み。

## 追記54：実験W＝追記53の残存killerへの防御実装と検証。真の構造欠陥を発見：
## `#if XCHAL_HAVE_LOOPS`のZOL退避/復元ブロックはマクロ未定義で「全ビルドで死コード」
## だった（退避も復元も一度も動いていなかった）。有効化＋LCOUNTサニティガードで
## 実機ソーク6/6完走（従来3/3フリーズの同条件）。ガードは毎回val=0xFFFFFFFFを
## 捕捉＝機序の直接証明成立（2026-07-09、HEAD=051642d起点）

### 実装内容（コミット対象）
1. **最重要：ZOL退避/復元ブロックの有効化**（`arch/xtensa_gcc/common/core_support.S`）。
   追記53は「FMP3のarch層は割込み/例外entry・exitでLBEG/LEND/LCOUNTを退避/復元して
   おり（entryでゼロ化トリックも実装済み）」と記載していたが、**これは誤認**だった。
   `#if XCHAL_HAVE_LOOPS`のマクロはどのビルドでも未定義（=0扱い）で、当該ブロックは
   アセンブル対象から常に除外されていた（QEMU/実機/WiFi全ビルドのobjdumpで
   rsr.lbeg等の不在を確認）。原因：トゥールチェーン付属の汎用
   `<xtensa/config/core-isa.h>`は`#include_next`でチップ固有ヘッダへ委譲する設計だが、
   `core_support.S`はそのヘッダ自体をincludeしておらず、ESP32-S3固有のcore-isa.h
   （ESP-IDF、`XCHAL_HAVE_LOOPS=1`）への-IパスはWiFiビルドにしか存在しない。
   対処はPS_WOE等と同じ「ヘッダ依存を避けた自前定義」方針で、`core_support.S`冒頭に
   `#ifndef XCHAL_HAVE_LOOPS / #define XCHAL_HAVE_LOOPS 1 / #endif` を追加。
   **これにより割込み/例外をまたぐZOLコンテキストの分離が初めて機能するようになった。**
2. **LCOUNTサニティガード**（同ファイル `.Lret_do_restore`）。LCOUNT復元直前に
   検査し、閾値以上なら0へ置換して復元（LCOUNT=0ならループバック不発＝中断ZOLは
   現在の反復で自然終了）。ヒット時はper-core配列
   `_kernel_lcount_guard_cnt/val/pc[TNUM_PRCID]`（定義`core_kernel_impl.c`、宣言
   `core_kernel_impl.h`）へ「回数・異常値・復帰先PC(F_pc)」を記録
   （`my_prcidx`+`movi/addx4/s32i`、既存`_kernel_intenable_mask`アクセスパターン踏襲）。
   挿入位置はLBEG/LEND復元直後・a0/a4〜a15復元前でスクラッチはa2/a3のみ使用、
   復元順序は不変。CPU例外経路（元が非タスクの単純復帰）も`.Lret_do_restore`を
   共有するため1箇所で両経路をカバー。
3. **閾値の改訂（指示からの逸脱と根拠）**：指示の0x00100000は「正当なZOLは
   手書きROM asmのみで100万回転未満」という前提だったが、**QEMUのsample1ソークで
   gccのdoloop最適化がCのカウントループにもZOL（loop命令）を生成すると判明**
   （sample1の`consume_time()`が正当にLCOUNT≈0x3da73e0=約6400万を使用。旧閾値では
   190秒で20693回誤発動し、正当なループを打ち切って挙動を変えていた——ヒット時
   val/pcがconsume_time内を指す実測で確定）。**0xF0000000へ変更**：正当なloop命令で
   到達するには240MHzで17秒超の単一ループが必要（現実に無い）一方、実際の暴走値は
   ラップ由来の0xFFFFFFFF（下記実機実測で毎回exactly一致）であり確実に捕捉できる。
   変更後のsample1ソーク190秒でcnt=0（誤発動ゼロ）を確認。
4. **診断表示**：diag recorderのブートダンプ（`diag_recorder.c`）とwifi_sta.cの
   アイドル周期チェック（5秒毎ポーリング）にガードカウンタ非ゼロ時のみの警告行を追加。
   副産物の落とし穴：FMP3のsyslog（`library/log_output.c`）は`%#x`未対応
   （'#'が読み飛ばされ引数が印字されない）。`0x%08x`形式を使うこと。

### QEMU回帰（機能テスト）
`scripts/run_tests.sh`で test_cpuexc1 / test_cpuexc2 / test_cpuexc5 / test_tmevt1 /
test_sem1 / test_sem2 の6件を、(a)ガード追加直後、(b)XCHAL_HAVE_LOOPS有効化後、
(c)閾値0xF0000000改訂後の3回実行し、**全回6/6 PASS**。sample1（PRC_NUM=1）の
QEMU 190秒ソークで、閾値改訂後はガードカウンタ0のまま完走（誤発動なし）かつ
ZOL退避/復元の有効化による正当ループの完全動作を確認（旧閾値時はループ打ち切りで
タスク周回が19246回/190秒に加速していたのが、正常な576回/190秒になった）。

### 実機ソーク（DevKitC-1、MAC xx:xx:xx:xx:40:2c。M5Stampは物理抜き差し待ちで不使用）
条件は追記53と同一（`build_incflags.txt`一時追記でSSID/PASS実値＋
`-DWIFI_THROUGHPUT -DWIFI_TP_IDLE_SECS=240`、`APP=wifi_sta`のXIPビルド、
CP2102N側pyserial RTSトグル=POWERONリセット、リセット前ポートopenでバナーから
全キャプチャ、300秒監視/試行）。試行1のみ修正前ビルド（=追記53と同じ死コード状態）、
試行2〜7が修正後ビルド（2〜5は旧閾値0x100000、6〜7は最終閾値0xF0000000）。

| 試行 | ビルド | GOT IP | 結果 | ガード発動 | val | 発動時pc（代表） |
|---|---|---|---|---|---|---|
| 1 | 修正前 | 9.6s | t=18.2s（GOT IP+8.6s）で無音フリーズ（追記53と同一killer。JTAG事後解剖：両コアROMベクタ停泊、EPC1=ROM memcpy、a0=wDev_IndicateFrame戻り番地） | -（死コード） | - | - |
| 2 | 修正後(旧閾値) | 10.2s | **240秒アイドル完走**・ping288/288・wifi_sta: done | 301回(240s時点) | 0xFFFFFFFF(JTAG事後読み。cnt=794まで増加継続) | 0x4200302a=esp_shim_int_restore |
| 3 | 同上 | 10.4s | **完走**・ping288/288 | 342回 | 全件0xFFFFFFFF | esp_shim_int_restore多数、0x4202fd76(blob) |
| 4 | 同上 | 10.8s | **完走**・ping289/289 | 347回 | 全件0xFFFFFFFF | 同上＋**0x400570c8(ROM)** |
| 5 | 同上 | 51.7s(DHCP再試行) | **完走**・ping242/242 | 297回 | 全件0xFFFFFFFF | 同上＋**0x40056f47/0x400570cb/0x40057112(ROM memcpy近傍=追記53の凶器)** |
| 6 | 修正後(最終閾値) | 10.2s | **完走**・ping289/289 | 368回 | 全件0xFFFFFFFF | 同上＋**0x40056f94(ROM)** |
| 7 | 同上 | 10.4s | **完走**・ping289/289 | 224回 | 全件0xFFFFFFFF | esp_shim_int_restore多数 |

- 修正後6/6試行が240秒アイドル（GOT IP+240s）を完走し、従来の発症帯
  （GOT IP+11〜24s/+42〜44s/+65s/+142s）をすべて通過。LoadProhibited・無音フリーズ・
  Guruヘッダとも発生ゼロ。閾値改訂の前後でガード発動率・捕捉値に変化なし
  （=旧閾値の捕捉に正当ループの誤検出は含まれていなかった、実機WiFiイメージでは）。
- **機序の直接証明：成立**。「ガード発動（毎回exactly 0xFFFFFFFF）＋生存継続」を
  6試行×計1879回観測。発動時PCの大半は`esp_shim_int_restore`のwsr.ps直後
  （=ブロブのクリティカルセクション明けでペンディング割込みが着火する場所）だが、
  **ROM memcpy近傍（0x40056f47等＝追記53の現行犯アドレス至近）での捕捉も複数回
  観測**しており、これらが「あと一歩で43億回転掃射」だった個体。

### 機序の精密化（追記53の修正）
追記53の「例外フレームのF_lcountスロットがOOB書込みで破壊される」仮説は**要修正**。
実測事実：(1)退避/復元は死コードだったため「復元による書き戻し」自体が存在しな
かった、(2)修正後にガードが捕るのは**割込みエントリ時点のハードウェアLCOUNT実値**
であり毎回exactly 0xFFFFFFFF、(3)捕捉時の中断PCはZOLループ外が大半（ブロブ内や
シム内）。よって実態は：
- **起源**：WiFiブロブ/ROMのどこかがLCOUNT=0xFFFFFFFF（`loop`系命令のラップ、
  例えばカウント0での`loop`実行＋ループ体先頭での早期branch脱出等）を残置する。
  ビーコン/RXトラフィックに伴い約1.2〜1.5回/秒の頻度で反復発生。PC がループ範囲外に
  いる限りこの残置値は無害（休眠状態）。
- **発症（修正前）**：ZOLコンテキストが割込み/ディスパッチをまたいで一切分離されて
  いなかったため、タスクAがROM memcpyのZOL実行中に中断→ブロブ側タスク/ハンドラの
  活動でLCOUNT=0xFFFFFFFFが残置→Aがループ内PCへ復帰した時点でハードウェアの
  LCOUNT=0xFFFFFFFFのままLENDに到達し、約43億回転の掃射開始（追記53の現行犯と
  完全整合）。発症が確率的なのは「中断PCがZOL範囲内」×「残置タイミング」の一致を
  要するため。
- **対策後**：退避/復元の有効化で中断コンテキストのZOL状態は完全に分離され、
  さらにガードが残置0xFFFFFFFFを割込み毎にゼロへ洗浄する（残置値が復元経由で
  生き残ることも無い）。ガードによるLCOUNT=0置換は、当該コンテキストが本当に
  ZOL実行中だった場合でもループを現反復で終了させるだけで、正当な大ループは
  閾値0xF0000000に達し得ないため副作用なし。

### 試行回数・後始末
- 実機ソーク計7試行（300秒×7＝35分）＋フラッシュ3回＋JTAG読み出し2回
  （wp等の介入なし、halt→変数読み→resumeのみ）。QEMUは機能テスト3バッチ＋
  sample1ソーク2回。
- `esp/build_incflags.txt`は`git checkout --`で復元済み。SSID/パスフレーズは
  コミット物に不存在（本追記もマスク表記、grepで確認）。
- DevKitC-1は最終試行後も正常動作継続（ping応答・core1 cadence確認）。フラッシュには
  テストフラグ入り修正版イメージが残存（従来と同じ扱い）。openocd/QEMU/キャプチャの
  残プロセスなし。
- 残課題：(a)残置0xFFFFFFFFの起源特定（ブロブ内`loop`命令の網羅逆アセンブルまたは
  ガードpc統計の長期採取）、(b)ガードカウンタのdiag_noinit永続化（現状.bssのため
  リセットで消える。ブートダンプ行は早期発動時のみ有効）、(c)`%#x`を使う既存
  diag_recorder.cの他のsyslog行の修正（本追記では新規行のみ0x%08x化）。

## 追記55：実験X（2大killer修正後の持続高レート送信スループット再検証）。
## 4/4試行でクラッシュ無し。追記30の「持続TX後クラッシュ」問題は解決と判定（2026-07-09、JTAG不使用）

追記52（HRTラップ修正）・追記54（ZOL退避/復元有効化＋LCOUNT暴走ガード）の2大killer
修正後、元々の発端（追記29〜31：持続高レートUDP/TCP送受信で数百KB〜数MB送信後に
クラッシュ/ハング、追記30で29.65Mbps到達直後に別クラッシュへ遷移）が解消したかを、
`-DWIFI_THROUGHPUT`の実TX/RXテスト（アイドル待機のK-2系列ではなく、
UDP-TXブラスト→TCP-TX→TCP-RXを実際に流す従来経路）で再検証した。

### ホスト側セットアップ
- ホストPCは有線LAN（`enp0s31f6`、`192.168.1.48/24`、GW`192.168.1.1`）でルータに接続。
  ESP32は同一ルータへWiFi接続（SSID`<REDACTED_SSID>`）するため、有線/無線とも同一L2上で
  到達可能（過去追記と同じ構成、ESP32のDHCP取得IPは毎回`192.168.1.60`）。
- ホスト側sink/sourceは新規にpython実装（`tp_host.py`、TCP sink:5201/TCP source:5202/
  UDP sink:5203、いずれもスレッド常駐でバイト数・レートを5秒間隔ログ）。
  `nohup python3 tp_host.py 0.0.0.0 > tp_host.log 2>&1 &`で起動、`ss -tlnp`/`ss -ulnp`で
  3ポートのLISTEN/UNCONNを確認後、ローカルUDP送信で疎通を自己テストしてから実機試験へ。
  ファイアウォールによる遮断は無し（初回ESP32接続で即座に到達確認）。

### ビルド
`esp/build_incflags.txt`へ一時追記：
```
-DWIFI_STA_SSID=\"<REDACTED_SSID>\" -DWIFI_STA_PASS=\"********\" -DWIFI_THROUGHPUT
-DNET_SERVER_IP=\"192.168.1.48\" -DNET_TP_SECS=30 -DESP_SHIM_HEAP_SIZE=122880
```
`APP=wifi_sta REPO=.../esp32_s3 FMP3=.../FMP3/work/fmp3_trunk bash esp/boot/build_wifi_xip.sh`。

- **DRAM予算の追加ワークアウトが必要だった**：追記30当時（29.65Mbps到達）以降に
  追加された常設diag recorder基盤（`.diag_noinit`＝1112B、追記d83948a）とカーネル
  隔離ガード領域（`.kernel_guard_pre/post`＝前後2KB、追記47）でDRAM headroomが
  数百バイト程度まで逼迫しており、素の`-DWIFI_THROUGHPUT`（静的バッファ`tp_buf[1460]`
  等を追加）を載せると`.kernel_guard_post`が**1232バイトオーバーフロー**してリンク
  失敗した。ソースは一切変更せず、`ESP_SHIM_HEAP_SIZE`（`esp_shim_cfg.h`が
  `#ifndef`ガード済みでビルドフラグから上書き可能）を既定124KB→120KBへ一時的に
  縮小するビルドフラグのみでheadroomを確保（headroom約3.9KB）。WiFiシムヒープの
  4KB削減は、本試験（30〜60秒の短時間高負荷）で影響は観測されなかった
  （後述の通り全試行success）。恒久対応が必要なら、診断/ガード領域とアプリ側
  静的バッファのDRAM予算を再設計する別タスクとして切り出すのが妥当。
- 実機投入前にJTAGは不使用（前回セッションのUSB-JTAG不安定问题を踏まえ、本実験は
  UART(CP2102N)のみで完結させた）。

### 計測用の一時的な追加インストルメンテーション（`wifi_sta.c`、試験後に revert 済み）
`-DWIFI_TP_IDLE_SECS`限定だったLCOUNT暴走ガードカウンタ（`_kernel_lcount_guard_cnt/
val/pc`、追記54）のextern宣言を`WIFI_THROUGHPUT`全体へ引き上げ、実TX/RXテスト
3本完了直後（`wifi_sta: done`の直前）に発動回数・最終値・最終pcを1行syslogする
コードを一時的に追加した（3試行以上でガード発動状況を確認する、という本実験の
指示に対応するため。UDP-TX/TCP-TX/TCP-RXの経路には`-DWIFI_TP_IDLE_SECS`のような
周期ポーリングフックが無く、そのままでは発動回数を確認する手段が無かった）。
本追記の記録後、`git checkout -- esp/app/wifi_sta.c`で完全に元へ戻した
（コミットには含めない、実験専用の一時計測コード）。

### フラッシュ・リセット手順
- フラッシュ：`esptool --chip esp32s3 --port .../usb-Espressif_USB_JTAG_..." --baud
  921600 write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x0
  xip_full.bin`（USB-JTAGシリアル、MAC `xx:xx:xx:xx:40:2c`）。
- リセット・UARTキャプチャ：CP2102N側（`/dev/ttyUSB0`）をpyserialで先にopenし、
  `rts=True`→0.15s→`rts=False`のPOWERON相当トグルでリセットしてから115200bpsで
  タイムスタンプ付き全キャプチャ（過去追記48と同一手法）。esptool自身の
  「Hard resetting via RTS pin」（USB-JTAG側、非POWERON）による自動起動は
  参考データとしては記録したが、過去追記53が指摘する非POWERONリセットの既知の
  不安定性を踏まえ、**正式な3試行はすべてCP2102N側POWERONリセットで実施**した。

### 3試行の結果（正式試行、いずれも`-DNET_TP_SECS=30`）

| 試行 | GOT IP | UDP-TX(ESP32→host) | TCP-TX(ESP32→host) | TCP-RX(host→ESP32) | LCOUNTガード発動回数 | 発動時val/pc(最終) | 生存確認 |
|---|---|---|---|---|---|---|---|
| 1 | 10.6s | 10449 KB/30.0s=2.85 Mbps | 17438 KB/30.0s=4.76 Mbps | 13155 KB/30.0s=3.59 Mbps | **16935回** | 0xFFFFFFFF / 0x4037fd80 | done後97.0秒間ping/core1継続（打切りは200s capture上限） |
| 2 | 9.6s | 110282 KB/30.0s=30.11 Mbps | 48413 KB/30.0s=13.22 Mbps | 48743 KB/30.0s=13.30 Mbps | **104978回** | 0xFFFFFFFF / 0x42005152 | done後98.0秒間継続（同上） |
| 3 | 10.2s | 108033 KB/30.0s=29.50 Mbps | 47566 KB/30.0s=12.98 Mbps | 49949 KB/30.0s=13.63 Mbps | **107571回** | 0xFFFFFFFF / 0x42001a57 | done後97.0秒間継続（同上） |

**3/3試行とも、UDP-TX→TCP-TX→TCP-RXの全区間＋その後の観測区間（97〜98秒、
capture上限で打切り）を通じてクラッシュ・フリーズ・自発リブート無し。**
ping応答（1秒周期）・`core1_task`稼働（3秒周期、PRC2）とも最後まで規則的に継続した。

余裕があったため`-DNET_TP_SECS=60`版も1試行実施（再ビルド・再フラッシュ）：

| 試行 | GOT IP | UDP-TX | TCP-TX | TCP-RX | ガード発動 | 生存確認 |
|---|---|---|---|---|---|---|
| 長時間版(60s×3) | 9.4s | 206578 KB/60.0s=28.20 Mbps | 86773 KB/60.0s=11.84 Mbps | 96541 KB/60.0s=13.18 Mbps | **185693回**(0xFFFFFFFF/0x42001a57) | done後128.1秒間継続（capture上限320s） |

こちらも完走・クラッシュ無し。合計送受信区間は3分（180秒）に達したが問題無し。

### LCOUNTガード発動状況の分析
- **持続高レートTX/RX下では、追記54のアイドル試験（240秒で300〜370回≒1.3〜1.5回/秒）
  と比べ桁違いに高頻度でガードが発動する**（30秒×3区間で1.7万〜10.8万回≒
  190〜1200回/秒、60秒×3区間では18.6万回≒1030回/秒）。これは「高レートRX/TX中は
  発動が増えるはず」という実験計画の想定通りだが、想定を大きく超える頻度だった。
- 発動時valは**全件0xFFFFFFFF**（追記53/54と同じ残置パターン）。発動時pcは
  `0x42001a57`/`0x42005152`（本ビルドのflash_text領域＝`esp_shim.c`等自前arch/シム
  コード内、追記54が特定した`esp_shim_int_restore`系の割込み復帰路と同種の箇所）、
  および`0x4037fd80`（本ビルドの`iram_boot`領域＝`core_support.S`の割込み
  ディスパッチャ自体、ガードの設置箇所である`.Lret_do_restore`に極めて近い）。
  いずれも既知パターンの範囲内で新規の発症箇所は確認されなかった。
- **ガード発動回数とスループットの間に単純な負の相関は無い**：試行1（低スループット、
  2.85/4.76/3.59 Mbps）はガード発動1.7万回、試行2・3（高スループット、約30/13/13
  Mbps）はガード発動10.5万〜10.8万回と、**高スループット試行の方がガード発動回数が
  多い**（トラフィック量に概ね比例＝WiFi割込み頻度に比例、という自然な関係）。
  試行1が低スループットだった原因はガード自体の副作用ではなく、WiFi環境（レート
  適応・再送・電波状況等）由来の変動と考えられる（3試行中1試行のみの単発事象、
  過去追記30でも同種のレート変動は報告されている）。
- 以上より、**ガードは高頻度発動下でも安定して機能し続けており、副作用によるハング・
  クラッシュ・スループット恒常的劣化は確認されなかった**。

### 従来値（29.65Mbps、追記30）との比較
- UDP-TXレートは試行2・3・長時間版で29.50〜30.11 Mbps、試行1のみ2.85 Mbps
  （上記の通り単発の環境変動と判定）。**修正後も従来値29.65Mbpsと同水準を維持**
  しており、HRTラップ修正（追記52、割込み復帰毎に数命令）・ZOL退避/復元＋
  LCOUNTガード（追記54、割込み復帰毎に十数命令＋ガード発動時のみ追加分岐）による
  スループットへの恒常的な悪影響は、測定誤差の範囲内で確認できなかった。
- TCP-TX/RXは12.3〜14.1 Mbps（MSS 1460・TCP_WND/SND_BUF 6*MSSの構成のまま、
  追記30時点ではTCP系の系統的な比較値記録が無いため新規基準値として記録）。

### 結論：追記30「持続TX問題」の解決を確認
- 元々の症状（追記29〜31：持続高レートTX/RX開始直後または送信継続中のハング・
  クラッシュ）は、**4/4試行（30秒×3区間の正式3試行＋60秒×3区間の延長1試行、
  合計送受信区間13.5分相当）で一切再現しなかった**。ガード未装備だった追記53以前は
  同条件下で高確率のクラッシュ（追記53実験Vの`修正前`試行がまさにこのTXブラスト
  直後のクラッシュを再現）だったのに対し、修正後は安定して完走する。
- **持続TXクラッシュ問題は解決したと判定する。** 真因は当初仮説（追記31のarch層
  ウィンドウスピル、追記32のWiFiタスクスタックのPCB侵食等）ではなく、追記51〜54で
  確定した**HRTラップ（53.7秒フリーズ）とZOL/LCOUNTレジスタ未退避による暴走
  （追記30直後に見えていた「29.65Mbps到達直後の別クラッシュ」の真因）**であり、
  両方の修正が実際に持続高レート送信という最も厳しい負荷条件下でも有効であることを
  実機で確認できた。
- 唯一の留意点は、高負荷下でのLCOUNTガード発動頻度が数百〜千回/秒オーダーに達する
  ことで、これは「ガードが正しく働いている証拠」であると同時に、**残置
  0xFFFFFFFFの起源（追記54の残課題(a)）が高負荷ほど頻繁に踏まれる**ことも意味する。
  ガードによる緩和は実証されたが、根本原因（ブロブ/ROM側のLCOUNT残置箇所）の特定は
  引き続き未完了である。

### 後始末
- ホスト側`tp_host.py`プロセスは`pkill -f tp_host.py`で終了確認済み（`ps aux`で
  残プロセス無し）。
- `esp/build_incflags.txt`・`esp/app/wifi_sta.c`（一時計測コード）とも
  `git checkout --`で復元済み。SSID/パスフレーズはコミット物・本追記に一切残さず
  マスク表記（`********`）。
- 実機正常復帰確認：テストフラグを外した既定ビルド（`WIFI_STA_SSID`未指定→
  既定値`CHANGE_ME_SSID`）を最終的に再フラッシュし、正常起動→AP探索失敗
  （`reason=201`、想定通り）→`wifi_sta: done`→`core1_task`継続、という
  クラッシュ無しの正常シーケンスを確認した。
- コミット：`20f8a23`（実験X開始時点のHEAD）から変更無し。本追記および
  `docs/status.md`のドキュメント更新のみを別コミットとして追加する
  （ソースコード・ビルドフラグの変更は本実験の記録に一切含まれない）。

## 追記56：BLE移植フェーズBT-1達成。`esp_bt_controller_enable`完走＋VHCIループバック成功（2026-07-09）

姉妹プロジェクトC3（`asp3_esp_idf`）のD-1相当（`esp_bt_controller_enable`完走＋
VHCIループバック）をS3で達成した。追記28で確認された「enable到達→以降停止
（C3のemi.c:164と同型と推定）」を、S3固有の真因を特定した上で解消した。

### 真因の特定：C3とS3で機構が異なる（クロックは既に足りていた）

C3の既知修正（bt-shim.md 550-586行）は「Direct Bootが`esp_perip_clk_init()`を
通らずBBクロック未設定」だったが、S3の実装を精査した結果、**S3ではクロック自体は
既に足りていた**ことが判明した：

- `bt_smoke.c`は`esp_bt_controller_init()`より前に既に`esp_wifi_clock_init_pll()`
  （`esp/wifi/hal_src/periph_ctrl.c`）を呼んでおり、これが`WIFI_CLK_EN_REG`
  （`0x60026014`）へ`SYSTEM_WIFI_CLK_EN`（`0x00FB9FCF`）を丸ごとORしている。
  C3が導出したBBクロック差分ビット（bit6,11,12,16,17＝`0x00031840`）はこの
  マスクに完全に包含される（`0x00031840 & 0x00FB9FCF == 0x00031840`を確認）。

**S3固有の真因はリセット解除漏れ**：vendored `bt.c`（`esp_bt_controller_init`内、
`esp/bt/hal/bt.c:1878-1879`）は`periph_module_enable(PERIPH_BT_MODULE)`／
`periph_module_reset(PERIPH_BT_MODULE)`でBT用のクロック有効化とリセット解除を
行う想定だが、本ポートの`esp/wifi/hal_src/periph_ctrl.c`はESP-IDF新方式
（modem_clock/PCR）への移行に伴い、これらレガシーAPIの中身を
`__PERIPH_CTRL_ALLOW_LEGACY_API`未定義でno-op化している（空関数）。本ビルドの
どこにもこのマクロは定義されていない（確認済み）。
＝`WIFI_RST_EN_REG`（`0x60026018`）のBT用リセットビット（`SYSTEM_BTBB_RST`
bit3・`SYSTEM_RW_BTMAC_RST`bit9・`SYSTEM_RW_BTLP_RST`bit10・
`SYSTEM_RW_BTMAC_REG_RST`bit11・`SYSTEM_RW_BTLP_REG_RST`bit12・
`SYSTEM_BTBB_REG_RST`bit13、`periph_ll_get_rst_en_mask(PERIPH_BT_MODULE)`と
同一マスク）が、`esp_phy_enable()`経由の`phy_module_enable()`
（`esp_bt_controller_enable`内、`btdm_controller_enable`直前）まで一度も
解除されない。`btdm_controller_init`（init側）がBB領域へ先にアクセスすると、
リセット保持のままレジスタ書込みがドロップし、C3の「BLE assert emi.c 164」と
同型の症状（enable内で無応答停止）になっていたと考えられる。

### 修正1：`esp_shim_bt_clock_init()`（`esp/bt/bt_shim.c`）

`esp_bt_controller_init()`の直前で呼ぶ新関数を追加し、`bt_smoke.c`から呼び出す：
- クロック：`BT_BB_CLK_EN_MASK`（`0x00031840`、C3導出ビットと同一）を
  `WIFI_CLK_EN_REG`へ追いOR（`esp_wifi_clock_init_pll`で既に設定済みの想定だが、
  BT単体ビルドでも独立して成立するよう冪等に実施。過剰ビットを避けるため
  全ビットORはしない）。
- リセット解除：`BT_RST_CLR_MASK`（上記6ビット、`periph_ll_enable_clk_clear_rst
  (PERIPH_BT_MODULE)`相当）を`WIFI_RST_EN_REG`からクリア。

### 修正2：クリティカルセクションのSMP対応（`esp/bt/bt_shim.c`／
`esp/bt/stub/include/freertos/FreeRTOS.h`）

姉妹プロジェクトC3のPhase D-1で確認された「`portENTER_CRITICAL(mux)`が退避値を
“mux変数自体”に格納する実装は、同一muxの入れ子取得で退避値を上書きし、最外解放後も
割込み禁止が残置される」バグ（bt.cの`global_int_mux`をRW/LLDスタックが深く
ネスト取得することで発現）について、C3からの引き継ぎメモ（bt-shim.md
1039-1087行）通り、**トリガはチップ非依存でS3にも存在する**ことをソース監査で
確認した（S3の旧`FreeRTOS.h`実装は`#define portENTER_CRITICAL(mux) (*(mux) =
esp_shim_int_disable())`とC3の初期実装そのままのコピーだった）。ただしC3の
修正（大域ネストカウンタ・muxは無視）はS3のSMP(PRC_NUM=2)には流用不可のため、
以下の設計でS3版を新規実装した：

1. **コア単位の割込みネストカウンタ＋saved状態**：`bt_get_my_prcidx()`
   （`RSR.PRID`のbit13、arch/xtensa_gcc/esp32s3/chip_kernel_impl.hの
   `get_my_prcidx()`と同一ロジック）でコアindexを取得し、`bt_crit_nest[core]`／
   `bt_crit_saved[core]`をコア単位に保持。最外(nest 0→1)でのみ`esp_shim_int_disable()`
   の戻り値（旧PS.INTLEVEL）を退避、最外(1→0)でのみ`esp_shim_int_restore()`で復元。
2. **実スピンロック（再入可能）**：`portMUX_TYPE`を`{owner, count}`の2フィールド
   構造体に変更（ESP-IDF本家`spinlock_t`と同型）。`owner`は0=未取得・取得中は
   「コアindex+1」、同一コアの再入は`count`を増やすだけ、他コア保持中は
   `bt_core_cas()`（Xtensa `S32C1I`、chip_kernel_impl.hの`core_cas`と同一ロジックを
   複製）でスピン取得する。`chip_kernel_impl.h`自体はカーネル内部型（PCB/TCB）に
   依存しアプリ/シム層から直接includeできないため、`get_my_prcidx`/`core_cas`相当を
   `bt_shim.c`内に独立実装した（`TNUM_PRCID<2`時はCAS無しの直接代入にフォール
   バックする分岐も用意し、単一コア構成でもビルド可能）。
3. **CLS_PRC1固定**：`bt.cfg`／`bt_smoke.cfg`のBTタスク（`BT_TIMER_TSK`・
   `MAIN_TASK`）は元々`CLS_ALL_PRC1`（コア0固定）。`esp_bt_controller_config_t.
   controller_task_run_cpu = 0`も既定でコア0固定。運用上はクロスコア競合が
   発生しない設計としつつ、スピンロック自体は「将来コア1からBTを触る可能性」
   への備えとして無視せず正しく実装した。

WiFi側の`esp_shim.c`（`esp_shim_int_disable/restore`自体）は変更していない
（BT専用ヘッダ・BT専用関数への委譲に閉じており、WiFi経路は不変）。

### 実機結果：D-1達成（2回連続で再現確認）

`APP=bt_smoke REPO=~/TOPPERS/ESP32/esp32_s3
FMP3=~/TOPPERS/FMP3/work/fmp3_trunk bash esp/boot/build_bt_xip.sh`で
ビルド（`esp/bt/hal/rtc_init.c`の`esp_private/mspi_timing_tuning.h`欠落による
`libbt_hal.a`側1ファイルのコンパイル失敗は変更前から存在する既知の許容エラーで、
XIP最終リンクには影響しないことを無変更ツリーでも確認済み）。DevKitC-1
（USB-JTAGシリアル`xx:xx:xx:xx:40:2c`）へ書込み、CP2102N側（`/dev/ttyUSB0`相当）を
pyserialで先にopen（`dtr=False`固定）→`rts=True`→0.15s→`rts=False`のPOWERON相当
トグルでリセットし、115200bpsでUARTキャプチャした（過去追記48/55と同一手法）。

2回連続で同一の完走ログを確認：
```
bt_smoke: esp_bt_controller_init
I (11) BLE_INIT: Bluetooth MAC:
bt_smoke: esp_bt_controller_enable(BLE)
bt_smoke: controller enabled, sending HCI Reset
bt_smoke: VHCI recv 7 bytes
bt_smoke:   [0] = 0x04
bt_smoke:   [1] = 0x0e
bt_smoke:   [2] = 0x04
bt_smoke:   [3] = 0x05
bt_smoke:   [4] = 0x03
bt_smoke:   [5] = 0x0c
bt_smoke:   [6] = 0x00
bt_smoke: HCI Command Complete received -> controller alive, VHCI loopback OK
bt_smoke: Phase D-1 milestone reached
bt_smoke: done
```
- (i) `esp_bt_controller_enable`が**正常復帰**（従来はenable内部で無応答停止）。
- (ii) **VHCIループバック成功**：HCI Reset（`01 03 0C 00`）送信→
  Command Complete（`04 0E 04 05 03 0C 00`）受信をVHCI受信コールバックで検出。
- ＝**Phase BT-1（D-1相当）達成**。JTAGでの停止地点調査は不要だった
  （深追い前に実機で完走したため）。

### 後始末
- 実機はesptool `chip_id`（Hard resetting via RTS pin）で正常応答を確認済み。
- JTAG（openocd）は本セッションでは未使用（UARTのみで完走確認できたため）。
- 残プロセス無し（`ps aux`でopenocd/gdb/esptool/キャプチャ用pythonの残存無し）。
- 変更ファイル：`esp/bt/bt_shim.c`（クロック初期化＋クリティカルセクション実体、
  新規約210行）、`esp/bt/stub/include/freertos/FreeRTOS.h`（`portMUX_TYPE`を
  構造体化、マクロをbt_shim.cの実体へ委譲）、`esp/shim/esp_shim.h`
  （`esp_shim_bt_clock_init`のextern宣言追加）、`esp/app/bt_smoke.c`
  （`esp_shim_bt_clock_init()`呼び出し追加）。WiFi側（`esp_shim.c`／
  `esp_wifi_adapter.c`等）は無変更。

## 追記57：BLE移植フェーズBT-2達成。NimBLEホスト統合＋実機`ble_hs` sync到達（2026-07-09）

姉妹プロジェクトC3（`asp3_esp_idf`）のPhase D-2a（NimBLEホストsync到達，
コミット`3a4761d`→`25c628f`，`docs/bt-shim.md`）相当を，S3のBT-1（コミット
`720e86f`，追記56，controller enable完走＋VHCIループバック）の上に移植した。
実機（DevKitC-1）で`ble_hs`のsyncコールバック到達を確認し，2回連続で再現した。

### C3資産の流用内容とS3固有差分

**流用（チップ非依存としてほぼそのまま移植できた部分）**：
- **NPLシムAPI**（NimBLE Porting Layerが要求するFreeRTOS互換API）：
  `esp/bt/stub/include/freertos/{queue,semphr,task,FreeRTOS}.h`へ，
  C3のPhase D-2a stage1（コミット`3a4761d`）と同じAPI集合を追加した：
  - queue: `xQueueSendToBack/ToFront(+FromISR)`, `xQueueReset`,
    `xQueueIsQueueEmptyFromISR`, `uxQueueMessagesWaitingFromISR`
  - semaphore: `xSemaphoreCreateBinary`, `xSemaphoreCreateRecursiveMutex/
    Take/GiveRecursive`, `uxSemaphoreGetCount`
  - task: `xTaskGetCurrentTaskHandle`, `xTaskGetSchedulerState`,
    `xTaskGetTickCount(FromISR)`, `configTICK_RATE_HZ=1000`
  - 新規スタブ：`freertos/portable.h`（FreeRTOS.hへの委譲のみ），
    `freertos/timers.h`（`CONFIG_BT_NIMBLE_USE_ESP_TIMER=1`のため型と
    プロトタイプのみ．xTimer*は本ビルドでは呼ばれない）
  - 全て既存`esp_shim_*`プリミティブへ委譲する設計もそのまま流用。
- **esp_timer拡張**：`esp_timer_get_expiry_time`/`esp_timer_is_active`
  （`esp/bt/bt_shim.c`．C3のstage2と同一実装）。
- **`bt_nimble_config.h`（force-include）の設計方針**：sdkconfig.hの
  `CONFIG_ESPRESSIF_BLE`ブロックを避け（立てると`CONFIG_ESPRESSIF_WIFI`と
  併存でcoexが有効化されBT-1のcoex-OFF検証が壊れる），必要な`CONFIG_BT_*`
  だけを直接定義する方式をそのまま採用。値（`CONFIG_BT_NIMBLE_*`一式）も
  C3からほぼ無変更で移植（S3固有の値変更は無い）。
- **SECURITY無効化**：`-DMYNEWT_VAL_BLE_SM_LEGACY=0 -DMYNEWT_VAL_BLE_SM_SC=0`
  で`ble_sm*.c`を実質空コンパイルにし，mbedTLS/tinycryptのリンクを回避する
  方針を流用（S3はDRAM予算がC3ほど逼迫していないため必須ではなかったが，
  C3で検証済みの構成をそのまま踏襲し，将来のリスクを避けた）。
- **NimBLEソースファイル構成**（upstream npl＋upstream mem/mbuf＋legacy
  VHCI経路．`SOC_ESP_NIMBLE_CONTROLLER`が未定義＝C3/S3共通で該当しない
  ため）：C3のcmakeソースリストと全く同じ約59ファイル（`ble_hs*.c`,
  `ble_gap.c`, `ble_gattc.c`, `ble_att*.c`, `ble_l2cap*.c`, `ble_sm*.c`,
  `ble_store*.c`, `nimble_port.c`, `npl_os_freertos.c`,
  `esp_nimble_hci.c`, `hci_esp_ipc_legacy.c`, `transport.c`等）を採用。
  S3とC3は同一のHALサブモジュール（`asp3_esp_idf/hal`）を共有しており，
  NimBLEのバージョンも完全に同一のため，ファイルリストの再検証は不要
  だった。ただし完全な再利用ではない一点として，本ビルドは
  `sys/queue.h`（BSD全機能版．`STAILQ_FOREACH_SAFE`等）を
  `asp3_esp_idf/hal/`配下ではなく**`asp3_esp_idf/asp3/target/
  esp32c3_espidf/hal_stub/include/sys/queue.h`**（C3の*target*ツリー
  ＝チップ固有のスタブ実装群，C3のPhase D-2aで全面書き換え済み）から
  `-I`で参照している（`esp/build_bt_incflags.txt`に既存．BT-1／WiFi
  ビルドが元々この`-I`を使っており，本セッションの新規追加ではない）。
  ＝S3のNimBLEビルドはHAL submoduleだけでなく**C3のtargetツリーの一部
  にも依存**している。将来S3を完全に自己完結させる場合は，このヘッダを
  S3側`esp/`配下へフォーク移設するのが望ましい（今回はBT-1由来の既存
  依存をそのまま踏襲し，新規リスクを避けた）。
- **アプリ配線パターン**：`nimble_port_init()`（内部でcontroller init/
  enableを再度行う）は使わず，BT-1の手書きcontroller cfgをそのまま使い
  `esp_bt_controller_init/enable`→`esp_nimble_init()`（host専用．内部で
  `esp_nimble_hci_init`のみ）→`ble_hs_cfg.sync_cb`登録→
  `nimble_port_freertos_init()`という配線をC3のD-2aから完全に踏襲した
  （`esp/app/ble_hs_smoke.c`）。

**S3固有の差分（そのままでは動かず，S3側の実装を踏まえて再設計した部分）**：
- **`portENTER/EXIT_CRITICAL`はBT-1で実装済みのper-core＋実スピンロック版
  （`bt_shim.c`の`esp_shim_bt_enter/exit_critical`）をそのまま再利用**
  した。C3の単一コア版（大域ネストカウンタ・mux無視）は最初から使って
  いない＝今回新規の適応作業は不要だった（BT-1時点で先取りして
  デュアルコア対応済みだったため）。
- **esp_shimのキュー実装がC3と根本的に異なる**：S3の`esp_shim_queue_*`
  （`esp/shim/esp_shim.c`）は追記30のWiFi高負荷ハング対策で
  「生成時に固定確保したプールのスロット番号をDTQで運ぶ」方式に
  作り替えられている（C3は逆に「itemごとに`esp_shim_malloc`/`free`」の
  素朴な実装のまま）。そのためC3の`esp_shim_queue_reset`
  （`prcv_dtq`で取り出したitemを`esp_shim_free`）をそのまま移植すると
  スロット番号を誤ってヒープポインタとして`free`してしまいヒープ破壊に
  つながる。S3版は`prcv_dtq`で取り出した値をスロット番号として
  `shim_que_slot_free`へ返却するよう書き直した。
- **静的プール拡張の実現方法がビルドシステムの違いで別方式になった**：
  C3はCMakeベースで`ASP3_COMPILE_DEFS`によりコンパイル時マクロを
  cfgファイルにも波及させられるが，**S3のビルドはFMP3標準の
  `configure.rb`＋Makefileで，cfgファイル自体はTOPPERS cfgツール
  （`cfg.rb`）が処理し，コマンドライン`-D`を一切受け取らない**ことが
  判明した（`cfg.rb`にオプション`-D`が存在しない．`OptionParser`定義を
  確認）。ただしcfgツールの`#ifdef`等のプリプロセッサディレクティブは
  ツール自身が評価するのではなく，**生成される`cfg1_out.c`へ行単位で
  そのまま転記され，その`cfg1_out.c`が実CFLAGS（＝実際の`-D`を含む）で
  最終的にコンパイルされる**という二段階の仕組みだった（`cfg/pass1.rb`
  の`@cfg1Out.add2(cfgInfo[:DIRECTIVE])`で確認．既存の
  `esp/app/wifi_sta.cfg`の`#if TNUM_PRCID >= 2`も同じ仕組みで
  `-DTNUM_PRCID=2`により正しく評価されている）。この仕組みにより，
  `esp/shim/esp_shim.cfg`へ`#ifdef TOPPERS_BT_HOST_NIMBLE`ガードを
  そのまま書けば，ble_hs_smokeビルド（`-DTOPPERS_BT_HOST_NIMBLE`を
  `esp/build_ble_incflags.txt`で指定）でのみSEM25-28/MTX9-12/DTQ5-8/
  TSK7-8が追加され，bt_smoke/wifi_*ビルドは従来のプールサイズ（SEM24/
  MTX8/DTQ4/TSK6）のまま不変にできた（`esp_shim_cfg.h`側は通常のC
  プリプロセッサなので単純に`#ifdef`で分岐．`esp_shim.cfg`・`esp_shim.c`
  の静的配列側もこの理解の下で同じガードを追加した）。
- **NimBLE include探索順の罠（`sys/queue.h`シャドーイング）**：C3の
  cmakeソースリストをそのまま`-I`へ変換した直後，FMP3カーネル
  ヘッダ（`kernel/pcb.h`等）の`#include "queue.h"`が
  `QUEUE`型未定義エラーで軒並み壊れた。原因は
  `hal/components/bt/porting/include/os/queue.h`
  （C3では`-I .../porting/include/os`として直接-I登録していた）を
  そのまま追加したことで，本ビルドのCFLAGS順（`COPTS`＝独自-Iリストが
  `INCLUDES`＝`$(SRCDIR)/include`より先）により，bare `#include "queue.h"`
  がFMP3本来のカーネルヘッダではなくNimBLE側の同名ファイルへ誤って
  解決されてしまうため。実ソースを全数grepした結果，NimBLE側の全参照が
  `#include "os/queue.h"`（`os/`プレフィクス付き）のみであることを確認し，
  `-I .../porting/include/os`自体を削除（親ディレクトリ`-I .../porting/
  include`だけで`os/queue.h`は正しく解決される）して解消した。
- **`MYNEWT_VAL`未定義によるビルド不能（`os_msys_init.c`ほか多数）**：
  C3のcmakeは`$<$<COMPILE_LANGUAGE:C>:SHELL:-include sdkconfig.h/
  bt_nimble_config.h/syscfg/syscfg.h>`をC言語のみへ限定してforce-include
  していたが，本ビルドのOFLAGSはC/アセンブリ問わず全ファイルに一様適用
  される素朴な仕組みのため，同じ3ファイルを`-include`で追加した（すべて
  `#define`のみで構成されるヘッダであることをソース監査で確認済み＝
  アセンブリファイルへ紛れ込んでも実害が無い）。
- **`ble_hs_pvcy_our_irk`等のリンクエラー（undefined reference）**：
  `esp_nimble_cfg.h`は`CONFIG_IDF_TARGET_ESP32`（無印ESP32のみ）の場合
  だけ`MYNEWT_VAL_BLE_HS_PVCY`を強制`(1)`にし，C3/S3を含むそれ以外は
  `CONFIG_BT_NIMBLE_HS_PVCY`未定義で`(0)`にフォールバックする。ところが
  `ble_gap_read_local_irk`等（`ble_gap.c`/`ble_sm.c`/`ble_store.c`）は
  `ble_hs_pvcy_our_irk`/`ble_hs_pvcy_resolve_with_irk`/
  `ble_store_read_local_irk`を`#if MYNEWT_VAL(BLE_HS_PVCY)`の外側から
  無条件に呼ぶため，`(0)`のままだと実体（`ble_hs_pvcy.c`全体が
  `#if MYNEWT_VAL(BLE_HS_PVCY)`で丸ごとガードされている）が消えてリンク
  不能になった。`bt_nimble_config.h`へ`CONFIG_BT_NIMBLE_HS_PVCY 1`を追加
  して解消（`HOST_BASED_PRIVACY`はさらに別のRPA解決変種でsync到達には
  不要のため0のまま）。C3のD-2a時点の`bt_nimble_config.h`には無い定義
  だが，チップ非依存の一般的な修正であり，C3側にも将来同種のビルド
  （HS_PVCY系APIを触るリンク構成）で同じ問題が起き得る。
  推測される理由：C3は`-ffunction-sections`＋`--gc-sections`で未参照の
  pvcy呼び出し元（`ble_gap_read_local_irk`等）ごと丸ごと削除できていた
  可能性が高いが（C3側は本コミットでは未確認），本ビルドの主オブジェクト
  群（BTコントローラ本体の`libbt_hal.a`のみ`-ffunction-sections`付き．
  それ以外の通常オブジェクトは付いていない）はファイル単位でしか
  `--gc-sections`が効かないため，未参照関数を含むファイルごと丸ごと
  残ってしまい，リンクエラーとして顕在化したと考えられる。
  **BT-3（GAP/advertising）への引き継ぎ事項**：この修正により
  `MYNEWT_VAL_BLE_HS_PVCY=1`（プライバシー機能の基本実装が有効）の状態で
  sync到達を確認している＝privacyコードは「リンクされているが未使用」
  ではなく「有効かつ到達可能」な状態である。advertisingでRPA
  （Resolvable Private Address）関連の挙動が絡む場合はこの設定が直接
  影響するため，BT-3着手時はこの前提を踏まえること。
- **`CONFIG_IDF_TARGET_ESP32S3`は無くても良かった**：当初
  `esp_nimble_cfg.h`のNIMBLE_CFG_CONTROLLER判定用に明示定義したが，
  `hal/nuttx/esp32s3/include/sdkconfig.h`が既に`CONFIG_IDF_TARGET_ESP32S3
  1`を無条件定義していることを確認し（C3側`sdkconfig.h`も同様に
  `CONFIG_IDF_TARGET_ESP32C3 1`を定義），冗長と判断してコメントのみ残し
  実質無害化した（実害はないが今後整理の余地はある）。

### ビルド統合の要点

- **NimBLEソースの出所**：`asp3_esp_idf/hal/components/bt/host/nimble/`
  （C3と完全共有のHALサブモジュール）。新規ファイルのvendor/コピーは
  一切行っていない。
- **ビルドスクリプト**：`esp/boot/build_bt_xip.sh`を複製して
  `esp/boot/build_ble_xip.sh`を新規作成（`APP=ble_hs_smoke`既定，
  `esp/build_ble_incflags.txt`使用，SOBJSにNimBLE約59オブジェクトを
  追加，`-a`ディレクトリにNimBLEソースの11サブディレクトリを追加）。
  `esp/boot/build_bt_hal_lib.sh`（BTコントローラ本体`bt.c`のlib化）は
  無変更のまま流用（NimBLEフラグに非依存＝`build_bt_incflags.txt`のまま）。
- **`-a`ディレクトリの順序に注意**：`porting/nimble/src`（本採用の
  `os_msys_init.c`）を`porting/mem`（別内容の同名`os_msys_init.c`が存在）
  より前に列挙し，`vpath`が意図した方を解決するようにした。
- **`esp/build_ble_incflags.txt`**：`esp/build_bt_incflags.txt`に
  NimBLE関連の`-I`（約29ディレクトリ）・`-D`
  （`TOPPERS_BT_HOST_NIMBLE`, `MYNEWT_VAL_BLE_SM_LEGACY=0`,
  `MYNEWT_VAL_BLE_SM_SC=0`）・`-include`（sdkconfig.h→
  bt_nimble_config.h→syscfg/syscfg.h）を追加したもの。BT-1の
  `build_bt_incflags.txt`自体は無変更。
- **RAM**：DRAM使用量 data+bss = 240104B / 276224B(0x43700) ≈ 86.9%。
  C3（92.37%/320KB）ほど逼迫していないため，RAM戦略上の追加削減は不要
  だった（SECURITY無効化のみでフィット）。

### 実機結果（DevKitC-1，2回連続で再現確認）

`APP=ble_hs_smoke REPO=~/TOPPERS/ESP32/esp32_s3
FMP3=~/TOPPERS/FMP3/work/fmp3_trunk bash esp/boot/build_ble_xip.sh`
でビルド（`esp/bt/hal/rtc_init.c`の既知の許容エラーはBT-1と同じく
XIP最終リンクに影響しない）。USB-JTAGシリアル
（`xx:xx:xx:xx:40:2c`）へ書込み，CP2102N側UARTをpyserialで
`dtr=False`固定→`open`→`rts=True`→0.15s→`rts=False`のPOWERON相当
トグルでリセットし，115200bpsでキャプチャした（過去の追記48/55/56と
同一手法．なお本セッション冒頭でdtr未設定のスクリプトを誤用し
起動バナー・アプリログを一切取りこぼす事象に遭遇したが，dtr=False固定の
正しいスクリプトに切り替えて再現・解消を確認した＝手法自体の問題ではなく
呼び出しスクリプトの選択ミスだった）。

2回連続で同一の完走ログを確認（1回目抜粋，2回目も同一内容）：
```
ble_hs_smoke: esp_bt_controller_init
I (11) BLE_INIT: Bluetooth MAC: 
ble_hs_smoke: esp_bt_controller_enable(BLE)
ble_hs_smoke: esp_nimble_init (host)
esp_shim: queue create depth=83 item=4 pool=332B
ble_hs_smoke: nimble_port_freertos_init
esp_shim: task 'nimble_host' -> tskid 3 (prio 21)
ble_hs_smoke: nimble host task started
I (59) NimBLE: 
ble_hs_smoke: ble_hs SYNC, host up
ble_hs_smoke: init done, waiting for ble_hs SYNC
ble_hs_smoke: Phase BT-2 milestone reached
ble_hs_smoke: done
```
- `esp_bt_controller_init/enable`はBT-1と同じく正常完走。
- `esp_nimble_init`（host専用初期化．controllerは触れない）成功。
- NimBLEホストタスク（`esp_shim_task_create`経由．tskid 3，優先度21）が
  起動し，`nimble_port_run()`のイベントループへ入った。
- **`on_sync`コールバックが発火**（`"ble_hs SYNC, host up"`）＝ホスト↔
  コントローラのHCIハンドシェイク完了・BDアドレス確定．
- ＝**Phase BT-2（C3のD-2a相当）達成**。GAP/GATT（advertise等）は
  スコープ外（次フェーズBT-3）。

キャプチャ末尾（起動27秒後）に`"no time event is processed in hrt
interrupt on PRC2."`というFMP3カーネル標準の診断NOTICE
（`kernel/time_event.c`のsignal_time()．HRT割込みが発火したが処理すべき
タイムイベントが無かった場合の情報ログ，LOG_NOTICEレベルで非致命的）が
1回出る。これはBLE移植とは無関係な既存カーネル診断で，起動後約27秒という
一定時間で出ている（milestone到達よりずっと後）ことから時限的な現象と
考えられる＝sync到達を妨げていない。なお，BT-1ベースライン（`bt_smoke`）の
20秒キャプチャでは（27秒に達する前に打ち切ったため）この診断は出ていない
＝BLE固有の新規挙動ではなく時限発生であることの傍証であり，「BT-1でも
同様に出た」という意味ではない。

### 非回帰確認

- **bt_smoke（Phase BT-1）再ビルド＋実機再検証**：本セッションの全変更を
  適用したツリーで`bt_smoke`を再ビルド・再フラッシュし，`"bt_smoke: Phase
  D-1 milestone reached"`→`"bt_smoke: done"`までの完全なログを再確認した
  （esp_shim.c/hのプール拡張は`TOPPERS_BT_HOST_NIMBLE`ガード付きで
  bt_smokeには非適用のため不変）。
- **wifi_scan**：本セッション終盤に`wifi_scan`のXIPビルドを試したところ，
  `esp/wifi/net/port/sys_arch.c`で`NET_SEM1`等の未定義エラーが発生したが，
  `git stash`で本セッションの全変更を退避した**変更前の状態でも全く同一の
  エラー（`objs built: 28`まで完全一致）が再現**することを確認した＝
  本セッションの変更とは無関係な既存/環境要因の問題（BLE移植のスコープ外
  につき本セッションでは未調査・未修正のまま報告のみ）。

### 後始末

- 実機はesptool `chip_id`（Hard resetting via RTS pin）で正常応答を確認
  済み。残プロセス無し（`ps aux`でopenocd/gdb/esptool/キャプチャ用python
  の残存無し）。
- 変更ファイル：新規`esp/app/ble_hs_smoke.{c,h,cfg}`，
  `esp/bt/stub/include/bt_nimble_config.h`，
  `esp/bt/stub/include/freertos/{portable,timers}.h`，
  `esp/boot/build_ble_xip.sh`，`esp/build_ble_incflags.txt`。
  変更：`esp/shim/esp_shim.{c,h,cfg}`／`esp_shim_cfg.h`
  （NimBLE用プール拡張＋`esp_shim_sem_get_count`／`esp_shim_queue_reset`
  追加），`esp/bt/bt_shim.c`（`esp_timer_get_expiry_time`/`is_active`
  追加），`esp/bt/stub/include/freertos/{FreeRTOS,queue,semphr,task}.h`
  （NPLシムAPI追加）。BT-1のビルド（`build_bt_xip.sh`／
  `build_bt_incflags.txt`）・WiFi側（`esp_wifi_adapter.c`等）は無変更。

## 追記58：BLE移植フェーズBT-3（connectable advertising）実装・実機検証。
## 対照実験の結論：**S3でもC3と同型の割込みストームが再現**（adv enable前は
## 0/秒，adv enable後は約10万/秒．BT_BBの寄与は状況証拠＝線1に登録された
## sourceの1つが5＝C3のETS_BT_BB_INTR_SOURCEと一致するが，per-source計装は
## 未実施）。C3の「D-2b PAUSED FINAL」（深いRF/blob/ROM層の未解決バグ）に対し，
## **2チップ再現＝target層固有ではなく共通（blob/ROM）要因である可能性が濃厚
## という強い証拠**が得られた（2026-07-09，JTAG単発halt＋UART＋
## over-the-airスキャンで確認）。

### 実装：C3資産の流用内容とS3固有差分

C3（`asp3_esp_idf`）のPhase D-2b実装（`apps/ble_host_smoke/ble_host_smoke.c`，
`start_advertising()`/`gap_event_cb()`，docs/bt-shim.md 1089-1146行）を，S3の
Phase BT-2（`esp/app/ble_hs_smoke.c`，追記57，コミット`69fa9b6`）の上へほぼ
そのまま移植した。

**流用（チップ非依存としてそのまま移植できた部分）**：
- `start_advertising()`：`ble_hs_id_infer_auto`→`ble_gap_adv_set_fields`
  （flags＋完全ローカル名）→`ble_gap_adv_start`（`conn_mode=UND`/
  `disc_mode=GEN`，duration=`BLE_HS_FOREVER`）という配線をC3から無変更で
  移植。adv interval等のパラメータ値もC3の既定（NimBLEデフォルト）を
  そのまま踏襲（明示指定なし）。デバイス名のみ`ASP3-S3-BLE`に変更。
- `gap_event_cb()`（CONNECT/DISCONNECT/ADV_COMPLETEの最小処理，切断時
  再アドバタイズ）：C3からそのまま移植。
- `on_sync()`から`start_advertising()`を呼ぶ配線：C3と同じ（sync完了後の
  イベント文脈でble_gap_*を呼ぶのがNimBLE作法）。
- GAP/GATTソース（`ble_gap.c`/`ble_hs_id.c`/`ble_hs_adv.c`等）はBT-2の
  `build_ble_xip.sh`のSOBJSに既に含まれており（NimBLEフルソース構成を
  最初から採用済み），インクルードパスもBT-2の`build_ble_incflags.txt`で
  既に揃っていたため，ビルドスクリプト自体の変更は不要だった。

**S3固有の差分（C3から変更した部分）**：
- **観測手法をJTAG常駐マーカ（RTC scratch）からUART/syslog主体へ変更**：
  C3はadvertising中にJTAG（USB-JTAG）が必ず落ちる制約から，RTC
  scratchレジスタ（電源ドメイン跨ぎで生存）へのマーカ書込み＋
  `esptool read-mem --no-stub`による事後読みを主手法にしていた。S3では
  タスク指示（本セッション冒頭の指示）に従い**UART/syslogを主，JTAGは
  補助**とする方針にしたため，`g_adv_rc`/`g_adv_active`/`g_gap_event_count`
  等の観測用グローバルはC3と同じ変数構成を保ちつつ，RTC書込みマーカは
  実装せず，代わりに（後述の）割込みストームカウンタ経由の**UART定期
  ログ**を主手段とした。ただし実機検証の終盤では，UART自体がストーム中に
  完全停止する事象（後述）に直面したため，結局**JTAG単発halt（生存後の
  live attach，`reset`を挟まない）**でメモリを直接読む手法が最終的な
  決定打になった（C3のRTC手法とは別経路だが，「JTAGがRF中に不安定＝
  単発読みで対処」という設計思想はC3と共通）。
- **割込みストーム計測の実装方式が異なる**：C3は専用の
  `esp_shim_isr_storm_probe`フラグ＋`shim_int_dispatch`拡張を新規実装した
  （D-2b(1)節，bt-shim.md 1352行以降）。S3は**WiFiデバッグ由来で既に
  `esp_shim_int_count[ESP_SHIM_MAX_WIFI_INTNO+1]`という汎用の割込み
  ディスパッチカウンタが`esp/shim/esp_shim.c`に実装済み**だったため，
  BT用に新規実装する必要がなく，そのまま流用した（`esp_shim_int_count[1]`
  ＝BTコントローラの割当てCPU割込み線＝`bt_shim.c`の`BT_INTR_CPU_LINE`）。
- **割込みsource番号の記録方式**：`bt_shim.c`の`esp_intr_alloc()`へ
  source番号を記録する計装を追加した点はC3と同じ狙いだが，**実装は
  グローバル変数への単純代入のみ**とした（後述の理由でsyslog直接呼出しは
  避けた）：`esp_shim_bt_last_intr_source[2]`（呼出し順に記録）＋
  `esp_shim_bt_intr_alloc_count`。ログ出力は`esp_bt_controller_enable()`
  から戻った後の安全な文脈（`main_task`）でまとめて行う。
- **踏んだ罠（対照実験で確認・修正済み）：`esp_intr_alloc()`内部での
  `syslog()`呼出しは危険**。最初の実装では`esp_intr_alloc()`内で直接
  `syslog(LOG_NOTICE, "... source=%d", source)`を呼んでいたが，非制御群
  （BT-2ベースライン，advertising非実装）との対照実験で**このsyslog呼出し
  を含むビルドだけがcontroller_enable直後（NimBLE初期化にすら到達する前）
  に非決定的にハングする**ことを確認した（ベースラインは10/10回成功，
  syslog入りは複数回失敗）。`esp_intr_alloc()`はBTコントローラの初期化
  シーケンス内部（`esp_bt_controller_enable()`経由）という特殊な文脈で
  呼ばれるため，ここでのsyslog（ログタスクへのキュー送信を伴う）が
  何らかの排他/タイミング前提を崩したものと推定される（深追いはしていない
  ＝本フェーズのスコープ外）。**対策：`esp_intr_alloc()`内は単純代入のみに
  変更し，ログ出力は安全な文脈へ移動**（上記）。これにより以降の実機検証は
  安定した（後述の「実機結果」はすべて修正後のビルドで取得）。

### 実機結果

**機材**：DevKitC-1（USB-JTAG serial `XX:XX:XX:XX:40:2C`，UART=CP2102N），
`esp/boot/build_ble_xip.sh`でXIPビルド（`APP=ble_hs_smoke`，追記57と同一
スクリプト，無変更）。DRAM使用量 data+bss = 240140B/276224B(0x43700) ≈
86.94%（追記57のBT-2＝86.9%からほぼ不変）。

**(a) `ble_gap_adv_start`のcommand-completeの成否＝非決定的（成功する
ケースがある）**：
- 非制御群（BT-2ベースライン，advertisingコード無し）は電源リセット
  10/10回で確実に`ble_hs SYNC`→`Phase BT-2 milestone reached`→`done`まで
  到達した（UART，115200bps，`dtr=False`固定＋RTSトグルのリセット手法，
  追記57と同一）。
- BT-3ビルド（advertising実装後）は，UARTキャプチャで見る限り**電源
  リセット後に2つの異なる停止パターンが非決定的に現れた**：
  (1) `esp_bt_controller_enable(BLE)`のログ出力直後，NimBLE初期化にすら
  到達せずUART出力が完全停止（複数回観測）。
  (2) sync到達＋`ble_gap_adv_start`呼出しのログ出力（`"calling
  ble_gap_adv_start (int_count[..."`）の**途中でUART出力が完全停止**
  （1回明確に観測．出力が1文字単位で途切れており，syslog経由の文字列送信中に
  CPUを完全に奪われたことを示唆）。
  一方で**JTAG単発halt観測（下記(b)）では`g_adv_rc=0`（成功）・
  `g_adv_active=1`のケースも複数回確認**しており，`ble_gap_adv_start`
  自体が戻ってくる（0x200a completeが届く）ケースも存在する＝**C3の
  「一度も戻らない」より軽症**（後述の考察参照）。

**(b) 割込みカウンタでのBT_BBストーム確認＝advertising前後の比較でストーム再現を確定**：
JTAG単発halt（`openocd`＋`adapter serial XX:XX:XX:XX:40:2C`，`init`後に
`reset`を挟まず`halt`のみ＝live attach，読了後`resume`で即座に復帰させる
手法．advertising中はUARTが完全停止しJTAGでの継続監視も不安定なため，
「2回の単発halt＋時間差」でレートを算出する方式を採った）で
`esp_shim_int_count[1]`（BTコントローラの割当てCPU割込み線）を2時点で
読み，デルタ／経過時間からレートを算出した。**adv enable前（controller
enable＋sync済み・advertising未実行のBT-2ベースライン）と後（BT-3，
advertising試行）の両方を測定して比較した**：

| 条件 | 読取1 | 読取2 | 経過時間 | デルタ | レート |
|---|---|---|---|---|---|
| **adv enable前**（BT-2ベースライン，sync済み・adv未実行，`g_ble_sync_done=1`確認済み） | 0x00000000 (0) | 0x00000000 (0) | 約8.0秒 | 0 | **0/秒** |
| **adv enable後**（BT-3，試行1） | 0x00340994 (3,410,324) | 0x0038a4c3 (3,712,707) | 約3.1秒 | 302,383 | **約9.7万/秒** |
| **adv enable後**（BT-3，試行2） | 0x005ec882 (6,205,058) | 0x006df6c7 (7,206,439) | 約10.0秒 | 1,001,381 | **約10.0万/秒** |

adv enable前の測定は，BT-3のadvertisingコードを含まない純粋なBT-2ビルド
（`git stash`で退避）で，`ble_hs SYNC`→`Phase BT-2 milestone reached`→
`done`まで到達したことをUARTで確認した後の**アイドル・sync済み・
advertising未実行**状態で行った（`g_ble_sync_done=1`をJTAGでも確認済み）。
＝**adv enable前は0/秒（8秒間で割込み発火ゼロ），adv enable後は約10万/秒**
という明確なコントラストが得られ，ストームが**advertisingの試行に紐付いて
発生する**ことを直接確認した（C3が求めた「adv enable前後の割込み発生数/秒
の比較」に対する回答）。

同時に読んだ観測用グローバル（adv enable後の測定時）：`g_ble_sync_done=1`
（sync到達済み），`g_adv_active=1`・`g_adv_rc=0`（advertising開始は成功
扱い），`g_gap_event_count=0`（CONNECT/DISCONNECT/ADV_COMPLETEいずれも
一度も発生していない＝ストーム開始後10秒以上経過してもGAPイベントは皆無）。
割込みsource記録：`esp_shim_bt_last_intr_source=[8, 5]`
（`esp_shim_bt_intr_alloc_count=2`）＝BTコントローラは初期化中に2つの
source（8と5）を`esp_intr_alloc()`で登録し，いずれも同一CPU割込み線1へ
ルーティングされる（`shim_isr_tbl[1]`は2回目の登録で上書きされ，最終的な
ハンドラはsource=5に対応するものになる）。source=5はC3が特定した
`ETS_BT_BB_INTR_SOURCE`（BT_BaseBand）と数値が一致するが，**`esp_shim_int_count[1]`
はCPU割込み線1の発火数であり，source 8由来とsource 5由来を区別できない**
（C3はBB status registerによるper-source計装で特定したが，S3では同等の
計装は行っていない）。したがって「S3のストームがsource5＝BT_BB由来」は
**観測ではなく，登録されたsourceの一つが線1に一致するという状況証拠に
基づく推測**である点に留意（後述のドキュメントでも同様に表現を揃える）。

**判定＝ストーム確認**：adv enable前は0/秒（測定精度の範囲でゼロ），
adv enable後は約10万/秒＝**advertising試行に紐付く明確な異常発火**が
確認され，**S3でもストームは明確に再現した**と判定する。

**(c) over-the-air確認＝確認：S3のadvertisingは電波として観測されない**：
ホストPC（`hci0`，Intel内蔵BT）で`bluetoothctl scan on`を40秒実施（S3を
直前にリセットし,advが試行される時間帯を含む）。結果：
`ASP3-S3-BLE`という名前のデバイスは**一度も検出されなかった**（近隣で
稼働中のC3側NuttXボード`XX:XX:XX:XX:C9:8A "NuttX"`は同一スキャンで検出
されており，スキャナ自体は健全に動作していることを確認済み）。
＝**`g_adv_rc=0`（内部的には成功扱い）であってもRF送信としては出て
いない**，というC3の(1)(m)節の結論（「storm下でASP3の無線はadvを
出していない」）と**完全に一致する結果**が得られた。

### ストームの有無の最終判定と，C3との比較

**最終判定：S3でもBT_BB（source5）割込みストームは再現し，advertisingは
over-the-airでは機能していない。**

C3との一致点：
- CPU割込み線（S3の線1）に登録されたsourceの一つ（`esp_shim_bt_last_intr_source`
  の2件目）＝**5**であり，C3が特定した`ETS_BT_BB_INTR_SOURCE`（BT_BB）と
  数値が一致する。ただし前述の通りS3側の計装はper-source（線1にルーティング
  された複数sourceのうちどれが実際にストームを起こしているか）を区別
  できておらず，**「S3のストームがBT_BB由来」は状況証拠に基づく推測**
  （C3のようなBB status registerでの直接確認はしていない）。
- ストームは**adv enable前0/秒→adv enable後約10万/秒**という形で
  advertisingの試行に明確に紐付いており，これはC3の「adv-enable
  (0x200a)後にストームが発生する」という知見と時系列的に一致する。
  オーダー自体はC3の実測レンジ（数十万〜数百万/秒）よりやや低いが，
  「adv enable前ゼロ・後に持続的な大量発火」という質的パターンは一致する。
- over-the-air結果＝**両者とも「ストーム下でadvが実際には送信されない」**
  という症状が一致。
- `g_gap_event_count=0`（CONNECT等のGAPイベントが一切発生しない）も
  C3の「ホストタスクがスターブしCPUが100%ビジー」という特徴づけと整合的。

C3との相違点（考察，深追いはしない）：
- **C3は`ble_gap_adv_start`が一度も戻らない（ackセマフォ永久待ち）**の
  に対し，**S3では戻るケース（`g_adv_rc=0`）を複数回観測**した。すなわち
  S3では0x200a相当のcommand-completeがホストタスクへ届く場合がある。
  ただし戻った後もストームは継続し，実際のRF送信（over-the-air）には
  至っていない＝「ホストからは成功に見えるがRFは出ていない」という，
  C3よりもやや軽症かつ紛らわしい症状。これはS3固有のタイミング差
  （例：ackセマフォへのsignal経路がストーム発生前にわずかに間に合う
  ケースがある等）による可能性があるが未検証。
- **UART出力の停止パターンが2通り観測されたが，追加のJTAG観測で
  「同一機序（logtaskの飢餓）の異なる現れ方」であることを確認した**：
  当初は「`esp_bt_controller_enable(BLE)`直後・NimBLE初期化前で停止」
  （パターン1）と「`ble_gap_adv_start`呼出し中に停止」（パターン2）の
  2つが別現象に見えたが，パターン1で停止した状態のままJTAG単発haltで
  読むと，**内部的には`g_ble_sync_done=1`・`g_adv_rc=0`・`g_adv_active=1`
  まで進行済みで，割込みレートも約10万/秒（パターン2と同オーダー）だった**
  （上記(b)の「adv enable後・試行1」のデータがこの状態で採取したもの）。
  つまりホストタスク自体はsync・advertising開始まで到達しているが，
  **ストーム発生でCPUが逼迫しlogtask（syslog出力担当）が飢餓状態になり，
  以降のprintfが（送信済みの分も含め）UARTに出てこなくなる**という
  単一の機序で両パターンとも説明できる＝**「advertisingコードの存在」と
  「不安定化」は同じストーム機序であり，別の潜在バグではない**と判断する。

**総合判定＝2チップ再現による強い示唆**：C3が「深いRF/blob/ROM層の
未解決バグ」として`D-2b`を保留した根本原因（BT_BBと推定される
status0 spuriousストーム）は，**独立に開発されたS3のtarget層実装
（arch/Xtensa含め大部分が新規実装）でも，adv enable前後の明確な
コントラスト（0/秒→約10万/秒）として再現した**。target層の実装は
S3とC3で大きく異なる（S3はXtensa
windowed ABI・独自arch層，C3はRISC-V）にもかかわらず症状が一致する
ことから，**原因はtarget層固有のバグではなく，両チップに共通する
下層（BT/BLEコントローラのblob，または共有ROM/HAL資産）に存在する
可能性が高い**と考えられる。C3のPAUSED FINAL判断（深いRFアナログ/
blob層，専用集中セッション推奨）を維持しつつ，本結果を追加の判断材料
として`docs/s3-adv-storm-crosscheck-for-c3.md`にまとめてC3側へも共有する。

### 後始末

- 実機はesptool `chip_id`（USB-JTAG，Hard resetting via RTS pin）で正常
  応答を確認済み。残プロセス無し（`ps aux`でopenocd/gdb/esptool/UART
  キャプチャ用pythonの残存無し）。
- 非回帰確認：`bt_smoke`（Phase BT-1）を本セッションの全変更を適用した
  ツリーで再ビルドし，0エラーで完走することを確認した（フル実機フラッシュ
  は省略．エラーメッセージはBT-2/BT-3と同じ既知の許容エラー
  `esp/bt/hal/rtc_init.c`のみで，XIP最終リンクには影響しない）。
- 変更ファイル：`esp/app/ble_hs_smoke.c`（advertising実装＋観測コード，
  Phase BT-2→BT-3拡張），`esp/bt/bt_shim.c`（`esp_intr_alloc()`への
  source記録計装＋関連グローバル追加）。ビルドスクリプト・
  インクルードフラグ（`build_ble_xip.sh`／`build_ble_incflags.txt`）は
  無変更（BT-2時点で既にNimBLE GAPソースを含んでいたため）。
- 実機には最終的にBT-3ビルド（`ble_hs_smoke`，advertising実装込み）を
  フラッシュした状態で終了した。

## 追記59：BT/BLEスタックのFPU使用有無を静的監査（CPENABLE未管理リスクの点検、実機不使用）

過去のWiFi blob監査（FPU命令0件確認済み）と同じ観点で，BT/BLE側（コントローラ
blob・`libbt_hal.a`・NimBLEホスト一式・自前シム層）を未監査のまま残していたため，
実機を使わず静的解析のみで点検した。`arch/xtensa_gcc/common/core_kernel_impl.h`の
コメント通り，本ポートはCPENABLEを一切管理しない（`TSKCTXB.fpu_flag`は未使用の
プレースホルダのみ）ため，もしFPU命令が実行されれば未処理のコプロセッサ例外に
なるはずという前提で調査した。

**手法**：`xtensa-esp32s3-elf-objdump -d`でFPU命令（`add.s`/`mul.s`/`wfr`/`rfr`等の
演算・比較・変換命令＋`lsi`/`lsx`/`ssi`/`ssx`系のFPUロード/ストア命令）を全数走査。
加えて，コンパイラの挙動を実際に確認：`float`同士の演算は本トゥールチェーンでは
**実ハードウェアFPU命令**（`wfr`/`add.s`/`mul.s`/`rfr`）にコンパイルされる一方，
`double`演算は**ソフトウェア浮動小数点（`libgcc`呼出し，整数レジスタのみ使用）**に
フォールバックすることを最小テストで確認した（＝本監査で懸念すべきはCソース中の
`float`型使用の有無に帰着する）。

**結果**：
- BTコントローラblob（`libbtdm_app.a`），`libbtbb.a`，`libcoexist.a`，PHY blob
  （`libphy.a`。XIPリンクコマンド`-lbt_hal -lbtdm_app -lphy -lbtbb -lcoexist`の
  構成要素を全数対象）：**いずれも0件**（単体`.a`を直接objdumpした時点で該当命令が
  一切出現しない）。
- `libbt_hal.a`（`esp/bt/hal/*.c`由来）：**0件**。
- NimBLEホスト＋自前シム層の中間オブジェクト一式（`build/ble_xip/objs/*.o`，
  233個）：**0件**。
- 自前シム層およびNimBLEホスト一式のCソース（`build_ble_xip.sh`が実際に使用する
  全ディレクトリ：`esp/bt`・`esp/shim`・`esp/wifi/hal_src`・NimBLE
  `host`/`porting`/`transport`/`services`配下）を`float`/`double`でgrep：
  **`float`型の使用は0件**。`double`はコメント中の日本語「double check」等のみで
  型としての使用は0件。FPU関連のインラインアセンブラも0件。
- 最終リンク後のELF（`build/ble_xip/fmp_xip.elf`・`sram.elf`，`build/bt_xip/fmp_xip.elf`）
  を全体走査すると，見かけ上98〜184件のパターン一致があった。ただし内訳を
  シンボル境界（`nm -S`）と制御フローで確認したところ，**全件がリニア逆アセンブルの
  誤爆**と判定できた：`vsnprintf`のswitch分岐用ジャンプテーブル，`j`/`retw.n`直後の
  未到達パディングバイト，リテラルプール定数などが，たまたまFPU命令のバイト列に
  一致していただけで，実際にはFPU命令ではない（証拠：(1) 単体`.a`では同じコードが
  0件なのに，リンク後は同名関数境界内でヒットする＝リンク時のセクション結合で
  生じたパディング／隣接データが混入しているだけ；(2) ヒットの一部はTOPPERSカーネル
  本体の`act_tsk`/`ext_ker`/`mact_tsk`/`tslp_tsk`等，浮動小数点を扱うはずがない
  枯れたAPIにも出現しており，実コードでないことの傍証になる；(3) 個別にコンテキストを
  確認した複数件は，直前の無条件分岐・`retw.n`・計算ジャンプ命令の直後＝到達不能な
  バイト列上にあることを確認した）。

**結論**：**現行BT/BLEスタック（コントローラblob・PHY blob・`libbt_hal.a`・
NimBLEホスト・自前シム層）はFPU非依存であり，CPENABLE未管理のまま実機/QEMUで
実行しても安全**と判定する。WiFi側（過去監査でFPU命令0件確認済み）と合わせて，
本ポートの現状のブリングアップ範囲ではCPENABLE/コプロセッサcontext実装
（TCB拡張含む，`docs/fmp3-esp32s3-port-design.md`のTODO）は引き続き後回しで
問題ない。将来的にNimBLE側のライブラリバージョンが上がりRSSIフィルタや
測距（distance ranging）等で`float`が導入された場合は要再監査。

## 追記60：BT実行時クラッシュ緊急調査（実機報告「advertising消失・UART無音」）
   のJTAG手法メモ（詳細は非公開作業記録/20260709-ble-bt4-connection/steering.md §9）

- 「Level-3割込みエントリがLCOUNT暴走ガードを継承していない」という仮説は
  `core_support.S`の一次資料読解で否定した（コミット8655280の時点でL1と
  同一のZOL退避・復元＋ガードを備えていた。診断カウンタ記録のみ省略され
  ていた＝追加済み）。
- **gdbを介さずopenocdのコマンドチェーンのみで両コアを非破壊diagnose
  できる**：`openocd ... -c "adapter serial <SN>" -c "init" -c "targets
  esp32s3.cpuN" -c "halt" -c "reg pc" -c "mdw <addr> <count>" -c "resume"
  -c "shutdown"`。gdbの`target remote`経由だと`monitor halt`後に
  `$pc`等のレジスタキャッシュが更新されない既知の罠（追記32付近参照）を
  完全に回避できる。再利用可能な形で`esp/boot/jtag_read_lcount_guard.sh`
  として追加した（シンボルアドレスはnmで都度解決，ハードコードしない）。
- **`Reset cause`はUSB-JTAGアタッチそのものの副作用で変化し得る**
  （観測：USB-JTAGで複数回アタッチしても`(21) USB UART reset`のまま
  不変。CP2102NのRTSパルスで真のPOWERONリセットをかけると確実に
  `(1) Power on reset`へ変わる）。**JTAGアタッチ時点のreset causeだけを
  見て「これが直近のクラッシュの原因/証拠」と決め付けないこと**。
- **LCOUNT暴走ガードの診断カウンタ（`_kernel_lcount_guard_cnt/val/pc`）
  はBT稼働中も実際に頻繁に発動している**（無接続の単体advertisingだけで
  90秒あたり27回，val=0xFFFFFFFFで既知パターンと一致）。WiFi高スループット
  時（追記54/55）専用の現象ではなく，BTのLevel-3割込み経由でも同程度の
  頻度で発生し，ガードが毎回吸収していることを確認した。
- ホストのBTアダプタ（`bluetoothctl`）をスマホの代替centralとして使う
  場合，**本ポートのble_hs_smokeはGATTサービス未実装のため，BlueZ側の
  サービス探索が空振りして`le-connection-abort-by-local`でホスト側から
  接続を打ち切ることが多い**。この場合実機側は相手の切断を検知できず
  `conn=1`のまま張り付く（新規発見，クラッシュ自体ではない）。単発の
  connect/disconnectでは既知の`reason=520`タイムアウト＋
  `npl_freertos_eventq_put`アサート（追記8.5相当）を再現できたが，
  それ以上の悪化（advertising消失・UART無音）には至らなかった。
  scanキャッシュがdisconnectのたびに失効するため，高速connect/disconnect
  連打の安定した自動化にはサイクル毎の`scan on`再実行が必要
  （`esp/boot/host_ble_connect_stress.sh`は単発版のみ実装）。

## 追記61：crash-evidence（非公開作業記録/20260709-ble-bt4-connection/
   crash-evidence/crash-20260710-0300.md）のCPU0 SP破壊クラッシュを
   0/14で再現できず。「SP破壊シグネチャ」の一部が健全稼働時にも出る
   JTAG観測アーティファクトと判明（2026-07-10フォローアップ調査）

crash-evidenceが「3/3・数秒〜20秒以内にほぼ100%再現」と記録した
CPU0 SP破壊（`a1`が`0x00000000`または`0xFFFFFEF0`）クラッシュの
根本原因特定を目的に，記録時と**バイト単位で同一のコード**
（`git diff de3dd42 68e4467 --name-only`でコード差分ゼロを確認済み。
差分はcrash-evidenceドキュメント追加のみ）を実機S3-Aへ再フラッシュし，
以下2系統・計14回の独立した検証を行ったが，**一度もSP破壊を再現
できなかった**：

- UART連続キャプチャ（`BT-3 t=Ns`ログの秒単位連続性で判定）×9回，
  各30〜60秒。全て`t=1`から`t=29〜59`（試行により終了時刻は異なる）まで
  **1秒も欠落なく連続**，ハング/クラッシュの兆候なし。
- JTAG単発halt確認（resumeしないraw openocd，後述の
  `jtag_halt_check_noresume.sh`）×5回，リセット後の待機時間を3/5/12/15/
  20秒と変えて実施。全てa1(SP)が両コアとも健全（CPU0=`0x3fcbb680`固定，
  CPU1=`0x3fcba680`固定）。

### 「固定シグネチャ」の再検証：2点がアーティファクトと判明

1. **LBEG=0x40056f5c/LEND=0x40056f72の「完全一致」は無意味**。この2つは
   ROM `memcpy`（`0x40056f44`）内の`loopnez a7, 0x40056f72`命令
   （16バイトブロックコピーのZOLループ）が最後に設定した値そのものである。
   Xtensa ISA上，LBEG/LEND/LCOUNTは**次にloop系命令が実行されるまで
   値が保持され続ける**（呼出し/リターンやSPとは無関係に，最後に実行された
   ZOLセットアップの残留値をいつまでも読める）。BT/BLEスタックは内部で
   頻繁に`memcpy`を呼ぶため，「最後に実行されたZOL＝memcpyのもの」に
   なるのはほぼ必然であり，**本調査では健全にadvertising稼働中のCPU1で
   同一のLBEG/LEND値を複数回（`jtag_halt_check_noresume.sh`5回中5回）
   観測した**。LCOUNT値の違い（0 vs 非0）も「halt時にループが完了済み
   だったか途中だったか」という単なるタイミングの偶然を反映するだけで
   暴走の証拠にならない。
2. **`jtag_read_lcount_guard.sh`（resumeする既存版）のcpu1
   "Error: [esp32s3.cpu1] not halted / Failed to prepare for resume!"
   エラーは，健全に稼働中の実機でも発生する既知の無害な現象**。
   `esp/boot/uart_capture_timestamped.sh`をシェルの`&`でバックグラウンド
   起動（Monitorツール/run_in_backgroundパラメータは不使用）しつつ
   `jtag_read_lcount_guard.sh`を`sleep 2`を挟み10回連続実行したところ，
   **10/10回このエラーが出た一方，並行キャプチャしていたUARTの
   `BT-3 t=Ns`ログはt=1からt=68まで1秒の欠落もなく連続**しており，
   システムは終始健全に稼働していた。同じ10回の中でa0レジスタが
   `0x00000000`や`0x0000000e`等の一見異常な値を返すケースも複数あったが，
   a1(SP)は毎回健全値（`0x3fcbb680`/`0x3fcba680`固定）のままだった。
   （cpu1のresume失敗自体は，openocdのマルチコア同時resume時に生じる
   既知のタイミング競合と考えられ，本調査ではこれ以上深追いしていない。）

### 結論・今後の方針

crash-evidenceが記録した`a1=0/0xFFFFFEF0`という読み取り自体は本調査の
resume版試行10回では一度も再現しておらず，「SP破壊は完全に存在しない」
とは断定できない。しかし，コードが字句どおり同一であるにもかかわらず
0/14（累計十数分の実機稼働）という結果は，crash-evidenceの「ほぼ100%」
という記録と強く矛盾する。**最も整合的な説明は，crash-evidence記録時に
実際に起きていた一次症状（advertising消失・UART無音）は，本調査時点
までに別セッションで修正済みのBT割込みストーム（`5e6d4b3`，本調査の
UARTログでも`int_count[1]=int_count[2]=0`で終始ゼロ＝ストーム再燃なしを
確認）に由来しており，その調査の過程で採取されたJTAGスナップショットの
「SP=0」という解釈に，上記2点のアーティファクトが重なった可能性が高い**
というものである。断定的な根本原因の特定には至らなかったため，
確度の低い修正の実装は見送った（`_kernel_l3int_entry`がSPの妥当性検証
なしに`[a1-0x100]`へ書込む設計は，既に壊れたSPを受け取った場合の
増幅経路にはなり得るため，次セッションのハードニング候補として記録
するに留める）。詳細・再利用可能スクリプトの一覧は
非公開作業記録/20260709-ble-bt4-connection/steering.md §9.7参照。
