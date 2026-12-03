#!/usr/bin/env bash
#
#  CP2102N RTSパルスのみで「真のPOWERONリセット」を発行する（フラッシュ
#  書込み・UARTキャプチャは行わない）。jtag_halt_check_noresume.sh等の
#  JTAG診断スクリプトと組み合わせて「リセット→N秒待機→JTAG読取り」の
#  再現手順を組み立てる際の最小部品。
#
#  使い方: esp/boot/rts_reset_only.sh [UART_PORT]
#
set -u
UART_PORT="${1:-/dev/serial/by-id/usb-Silicon_Labs_CP2102N_USB_to_UART_Bridge_Controller_b62c67d92285ec11a108012c19c2d21c-if00-port0}"

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
if [ -z "$PY" ]; then
    echo "esptool用python venvが見つかりません" >&2
    exit 1
fi

"$PY" - "$UART_PORT" << 'PYEOF'
import serial, time, sys
port = sys.argv[1]
ser = serial.Serial()
ser.port = port
ser.baudrate = 115200
ser.dtr = False
ser.rts = False
ser.open()
time.sleep(0.05)
ser.setRTS(True)
time.sleep(0.15)
ser.setRTS(False)
ser.close()
print("reset pulsed")
PYEOF
