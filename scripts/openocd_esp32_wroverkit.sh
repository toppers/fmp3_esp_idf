#!/bin/bash
#
#  ESP-WROVER-KIT（無印ESP32 / classic, Xtensa LX6 デュアルコア）向け OpenOCD 起動。
#  W0（LX6 SMP）ブリングアップのJTAGデバッグ用。両コア(esp32.cpu0/cpu1)を halt/
#  レジスタ確認できる。UARTコンソール(ttyUSB1=FT2232 ch B)と並行使用可（本スクリプトは
#  FT2232 ch A=JTAG=USB interface 0 を使う）。
#
#  前提：WROVER-KITの JP8 を短絡してJTAGを有効化しておくこと（工場出荷時は開放）。
#
#  使い方：
#    scripts/openocd_esp32_wroverkit.sh           # OpenOCD をフォアグラウンド起動(gdbポート3333)
#  別端末で GDB：
#    <gdb> <ELF> -ex "target extended-remote :3333" \
#                -ex "mon reset halt" -ex "thb sta_ker" -ex c
#    （<gdb> = ~/tools/espressif/tools/xtensa-esp-elf-gdb/17.1_20260402/xtensa-esp-elf-gdb/bin/xtensa-esp32-elf-gdb）
#
#  注意：
#  - 接続中のFT2232はWROVER-KITのみ（by-id: usb-FTDI_Dual_RS232-HS-*）。他にFT2232を
#    挿すと区別不可なので単独接続で使う。C3(ttyACM1/2)・C5#2(ttyACM3/ttyUSB2)・C6には触れない。
#  - esptool書込み(ttyUSB1)とOpenOCD(ch A)を同時に走らせない（リセット線が競合しうる）。
#    書込み→OpenOCD attach、の順で。
#
set -eu

OOCD_ROOT="$(ls -d "$HOME"/tools/espressif/tools/openocd-esp32/*/openocd-esp32 2>/dev/null | tail -1)"
[ -n "$OOCD_ROOT" ] || { echo "openocd-esp32 が見つかりません"; exit 1; }
OOCD_BIN="$OOCD_ROOT/bin/openocd"
OOCD_SCRIPTS="$OOCD_ROOT/share/openocd/scripts"

echo "OpenOCD: $OOCD_BIN"
echo "board  : esp32-wrover-kit-3.3v.cfg (interface/ftdi/esp_ftdi.cfg + target/esp32.cfg)"
echo "gdbポート: 3333 / telnet: 4444"
echo "（JP8短絡が必要。両コア未検出ならJP8とケーブルを確認）"

exec "$OOCD_BIN" -s "$OOCD_SCRIPTS" \
    -f board/esp32-wrover-kit-3.3v.cfg \
    "$@"
