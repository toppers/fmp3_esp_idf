# M5Stack CoreS3 サンプルアプリ ビルド・実行手順書

`m5/app/` 配下の3アプリ（`m5_cores3_demo`／`m5_cores3_eval`／`m5_wifi_smoke`）を
ビルドし、実機（M5Stack CoreS3）で動かす手順。fresh clone からの一般セットアップ
（submodule init・`esp/ld` symlink・トゥールチェイン導入）は `CLAUDE.md`「fresh clone
からビルドするには」節が正本なので、本書では前提として済んでいるものとする。

## 1. 3アプリの位置づけ

| アプリ | ディレクトリ | `A1_M5_APP` | 役割 |
|---|---|---|---|
| `m5_cores3_demo` | `m5/app/m5_cores3_demo/` | `demo` | FMP3 の使い方を示す最小サンプル。診断・AC判定・NCは持たない |
| `m5_cores3_eval` | `m5/app/m5_cores3_eval/` | `eval`（既定） | 診断・評価アプリ（旧称 `m5_display_smoke`）。AC判定・NC・生存記録等の回帰資産 |
| `m5_wifi_smoke` | `m5/app/m5_wifi_smoke/` | `wifi` | `m5_cores3_eval` に Wi-Fi を足した合成構成（段階1(a)） |

golden 7 preset のうち `seam-s3-m5`＝`m5_cores3_eval`（既定 `A1_M5_APP`未指定）、
`seam-s3-m5-wifi`＝`m5_wifi_smoke` を使う。`m5_cores3_demo` 用の preset は無く、
下記のとおり `cmake -S . -B` で直接指定する（golden 対象外なので preset 化していない）。

## 2. 共通のビルド環境変数

preset を使わない（`m5_cores3_demo` の）configure では、preset の `environment` が
自動適用されないため、shell で明示的に export すること（忘れると objdump が
見つからずに失敗するか、`__DATE__`/`__TIME__` が変わって再現性が壊れる）。

```bash
export XTENSA_ESP_ELF_BIN="$HOME/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin"
export PATH="$XTENSA_ESP_ELF_BIN:$PATH"
export SOURCE_DATE_EPOCH=1500000000
export LC_ALL=en_US.UTF-8
```

## 3. `m5_cores3_demo` のビルド

### 3-1. 最小構成（カメラ／RTC／IOエキスパンダ／光センサのみ。SD・オーディオ無し）

```bash
cmake -S . -B build/m5-demo -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32s3.cmake \
  -DA1_CHIP=esp32s3 -DA1_VARIANT=m5 -DA1_CONSOLE_USJ=ON -DA1_M5_APP=demo
cmake --build build/m5-demo
# → build/m5-demo/xip/app_xip.bin
```

カメラ・RTC・IOエキスパンダ（AW9523）・光センサ（LTR-553内蔵／DLight外部Port A）は
このコマンドだけで有効（`m5/drivers/` の共有ドライバとして無条件リンクされるため）。
SD・オーディオ機能はこの構成では **スタブ化**され、`m5_demo_sd_init()`/
`m5_demo_audio_tone()` は何もしない（黙って失敗するのではなく、常に no-op で返る）。

### 3-2. フル機能構成（+ microSD/FatFs + オーディオ）

事前に依存ライブラリを1回だけ生成する（未生成だと configure が
`FATAL_ERROR` で欠落先を明示するので、そのメッセージに従えば良い）：

```bash
bash esp/boot/build_sdspi_lib_espidf_esp32s3.sh   # libsdspi.a
bash esp/boot/build_i2s_lib_espidf_esp32s3.sh     # libi2s.a（SDSPIのGDMA/clk_tree供給にも必須）
```

注意（2026-08-01 実測で踏んだ罠）：`-DA1_M5_SDSPI=ON` **単体だけ**では GPIO/GDMA/
clk_tree を供給できずリンクが壊れる。`-DM5U_WITH_AUDIO=ON`（または
`-DA1_M5_SD_NOLCD=ON`）を**必ず**併せて指定すること。

```bash
cmake -S . -B build/m5-demo-full -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-xtensa-esp32s3.cmake \
  -DA1_CHIP=esp32s3 -DA1_VARIANT=m5 -DA1_CONSOLE_USJ=ON -DA1_M5_APP=demo \
  -DA1_M5_SDSPI=ON -DA1_M5_FATFS=ON -DA1_M5_FAT_WRITE=ON -DM5U_WITH_AUDIO=ON
cmake --build build/m5-demo-full
```

| フラグ | 既定 | 効果 |
|---|---|---|
| `A1_M5_SDSPI` | OFF | ESP-IDF SPIマスタ+sdmmcでmicroSDを実際に読み書きする土台 |
| `A1_M5_FATFS` | OFF | 上記の上にFatFs(読み出し)を載せる（`A1_M5_SDSPI=ON`前提） |
| `A1_M5_FAT_WRITE` | OFF | FatFsの書込みパスを有効化（`A1_M5_FATFS=ON`前提。デモの`demo_log.txt`追記に必須） |
| `M5U_WITH_AUDIO` | OFF | M5Unified の Speaker/Mic をリンクに含める（デモの起動音に必須。SDSPI構成でも上記理由で必須） |

### 3-3. 動作（タッチスクリーンを押すたびに）

起動すると画面上部に IMU 合成加速度・タッチ回数、下段に RTC 日時・IOエキスパンダ
生値・LTR553照度・DLight照度（未装着なら `(not attached)`）のダッシュボードが
500msごとに更新される。タッチを検出すると、その1回だけ：カメラフレームを画面いっぱいに
表示 → （SD有効なら）`0:/demo_log.txt` へ1行追記 → （オーディオ有効なら）短いビープ音、
の順に実行する（毎周期ではなく明示的なタッチ操作にのみ結びつけている——鳴りっぱなし・
書きっぱなしを避けるため）。

## 4. `m5_cores3_eval` のビルド（診断アプリ）

```bash
cmake --preset seam-s3-m5 && cmake --build --preset seam-s3-m5
# → build/seam-s3-m5/xip/app_xip.bin
```

こちらは golden 追跡対象（`seam-s3-m5` preset）。診断・段階トレース・AC判定用の
opt-inフラグが非常に多く（`A1_M5_WITH_CAM`／`A1_M5_CAM_SAVE`／`A1_M5_SD_NOLCD`／
`M5_DIAG_STAGE1` 等）、本書では網羅しない——`CMakeLists.txt` 内の該当 `option()` 直上
コメントと `非公開作業記録/` 配下の各調査記録が正本。golden 構成（既定オプション、
`A1_ALLOW_NONGOLDEN=ON` 無し）以外のフラグを立てたビルドは golden 照合に使えない点に
注意。

## 5. `m5_wifi_smoke`（Wi-Fi 合成構成）のビルド

```bash
bash esp/boot/build_wpa_libs_espidf_esp32s3.sh
bash esp/boot/build_mbedtls_tls_espidf_esp32s3.sh
bash esp/boot/build_lwip_lib_espidf_esp32s3.sh
cp esp/boot/wifi_credentials.sh.example esp/boot/wifi_credentials.sh   # 初回のみ。SSID/PASSを編集
cmake --preset seam-s3-m5-wifi && cmake --build --preset seam-s3-m5-wifi
# → build/seam-s3-m5-wifi/xip/app_xip.bin
```

`wifi_credentials.sh` はPCローカルのファイル（gitignore対象）で、SSID/PASSが
バイナリに焼かれる。golden 照合は「creds が同じなら MATCH、違えば DIFF（退行ではない）」
という前提つき（詳細 `非公開作業記録/20260730-golden-path-independence/RESULT.md`）。

## 6. 実機（CoreS3）への書込み

3アプリとも書込み手順は共通（違うのは焼く `app_xip.bin` だけ）。

### 6-1. bootloader/partition-table（初回のみ・以後は使い回せる）

```bash
bash esp/boot/build_seam_s3_bootloader_esp32s3.sh
# → esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin
# → esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin
```

### 6-2. 書込み

CoreS3 は外付けUARTブリッジを持たず、内蔵 USB-Serial-JTAG（USJ）のみで書込み・
コンソール採取の両方を行う（`A1_CONSOLE_USJ=ON` が3プリセットとも既定）。ポートは
`/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<MACアドレス>-if00`
の形で現れる（`ls /dev/serial/by-id/` で確認。個体のMAC・ポート番号は機材ごとに
異なるので、**記録ではなく `ls`/`uhubctl` の実測を信じること**）。

```bash
PY=python3   # esp-idf付属のesptoolを使う場合は該当venvのpythonに読み替え
PORT=/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_XXXXXXXXXXXX-if00
BL=esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin
PT=esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin
APP=build/seam-s3-m5/xip/app_xip.bin   # 焼きたいアプリの app_xip.bin に差し替える

"$PY" -m esptool --chip esp32s3 --port "$PORT" --baud 921600 --after watchdog_reset \
  write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x0 "$BL" 0x8000 "$PT" 0x10000 "$APP"
```

書込み出力に `Hash of data verified` が3回（bootloader/ptable/app）出ていることを
確認する。`write_flash` 後は `watchdog_reset` で自動的に再起動する。

### 6-3. コンソール採取

```bash
python3 - "$PORT" 115200 <<'PY'
import sys, time, serial
port, baud = sys.argv[1], int(sys.argv[2])
s = serial.Serial(port, baud, timeout=0.2)
s.dtr = False; s.rts = False
deadline = time.monotonic() + 20
buf = b""
while time.monotonic() < deadline:
    buf += s.read(4096)
sys.stdout.write(buf.decode("utf-8", errors="replace"))
PY
```

`watchdog_reset` でUSBが張り直されるため、書込み直後は `$PORT` が一瞬消えて再度
現れる（`ls`でポーリングして待つのが安全。既存の `esp/boot/flash_and_capture_m5_cores3_*.sh`
群が同じ作法で待ち合わせている）。

## 7. 参考：`m5/` を触った後は golden を確認する

`m5/` 配下（`m5/app/`・`m5/drivers/`・`m5/shim/` 等）を編集した commit では、
golden 7構成のうち `seam-s3-m5`／`seam-s3-m5-wifi` の2構成は変わって当然だが、
残り5構成（`seam-s3-smp`／`seam-s3-wifi`／`seam-s3-ble`／`seam-lx6-smp`／
`seam-lx6-wifi`）は **バイト不変であるべき**。確認方法：

```bash
PRESETS=ALL bash 非公開作業記録/20260730-golden-path-independence/preset-matrix-run.sh
```
