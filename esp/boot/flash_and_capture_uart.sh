#!/bin/bash
#
#  実機(既定S3-A/DevKitC-1)へXIPイメージ(xip_full.bin相当)を書込み、
#  CP2102N UART0ブリッジのRTSトグルによる「真のPOWERONリセット」
#  （esptoolのJTAG経由hard resetとは別物。JTAG_DEBUG.md追記48/53以降で
#  確立した手法：非POWERONリセットは早期ブートで不安定になり得るため、
#  ブート初期経路の検証には必ずこちらを使う）でリセットしてから、
#  UARTコンソールをN秒間キャプチャする汎用スクリプト。
#
#  ble_xipのZOL修正検証（verify_ble_xip_zol_fix.sh）専用ではなく、
#  「イメージを焼いて真のPOWERONリセットでUARTログを取る」という
#  実機検証の共通部分を切り出したもの。BT-4（タスク優先度修正等）の
#  実機間接確認にもそのまま再利用できる。
#
#  使い方:
#    bash esp/boot/flash_and_capture_uart.sh <bin_path> [capture_sec] [outfile]
#
#  環境変数（既定はS3-A/DevKitC-1、esp/boot/dut_macs.local の台帳から引くby-idパス）:
#    JTAG_PORT   フラッシュ書込み用USB-JTAGシリアル
#    UART_PORT   コンソールUART0（POWERONリセット制御にも使用）
#    FLASH_ADDR  書込み先フラッシュアドレス（既定0x0、2部構成xip_full.bin用）
#
#  終了コード: 0=フラッシュ・キャプチャとも成功。キャプチャ結果の合否判定は
#  呼び出し側（バイト列を見て判定するスクリプト）の責務であり、本スクリプトは
#  行わない。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u

JTAG_PORT="${JTAG_PORT:-/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(dut_mac_uc 402c)-if00}"
UART_PORT="${UART_PORT:-/dev/serial/by-id/usb-Silicon_Labs_CP2102N_USB_to_UART_Bridge_Controller_b62c67d92285ec11a108012c19c2d21c-if00-port0}"
FLASH_ADDR="${FLASH_ADDR:-0x0}"

BIN="${1:?usage: flash_and_capture_uart.sh <bin_path> [capture_sec] [outfile]}"
SEC="${2:-20}"
OUT="${3:-/tmp/flash_and_capture_uart_$(date +%Y%m%d_%H%M%S).txt}"
#  採取ログの伏字化（秘密がログに焼かれるのを止める。scripts/redact_secrets.sh）
#  repo root は台本冒頭で 1 度だけ解決する。解決できなければ**採取を始めない**。
#    トラップから `|| true` と `>/dev/null 2>&1` を外した（fail-open だった。
#    詳細と失敗経路 2 つは esp/boot/redact_on_exit.sh の冒頭に書いてある）。
. "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
if [ -z "$PY" ]; then
    echo "esptool用python venvが見つかりません" >&2
    exit 1
fi
if [ ! -f "$BIN" ]; then
    echo "イメージが存在しません: $BIN" >&2
    exit 1
fi

echo "--- flash: $BIN -> $JTAG_PORT @ $FLASH_ADDR ---"
"$PY" -m esptool --chip esp32s3 --port "$JTAG_PORT" --baud 921600 write_flash \
    --flash_mode dio --flash_freq 80m --flash_size 16MB "$FLASH_ADDR" "$BIN"
FLASH_RC=$?
if [ "$FLASH_RC" -ne 0 ]; then
    echo "フラッシュ失敗 (rc=$FLASH_RC)" >&2
    exit 1
fi

echo "--- POWERON reset (CP2102N RTS pulse) + capture ${SEC}s -> $OUT ---"
python3 - "$UART_PORT" "$SEC" "$OUT" << 'PYEOF'
import serial, time, sys
port, sec, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
ser = serial.Serial()
ser.port = port
ser.baudrate = 115200
ser.timeout = 1
# dtr/rtsは必ずopen前に明示設定する（未設定のままopenすると起動バナーの
# 冒頭を取りこぼす事故が過去に発生した＝JTAG_DEBUG.md追記57参照）。
ser.dtr = False
ser.rts = False
ser.open()
time.sleep(0.2)
ser.setRTS(True)    # CP2102N RTS -> EN。H->Lパルスで真のPOWERON相当リセット
time.sleep(0.15)
ser.setRTS(False)
end = time.time() + sec
buf = b''
while time.time() < end:
    d = ser.read(1024)
    if d:
        buf += d
ser.close()
open(out, 'wb').write(buf)
print("captured %d bytes" % len(buf))
PYEOF
CAP_RC=$?
exit $CAP_RC
