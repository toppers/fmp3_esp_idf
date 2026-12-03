#!/usr/bin/env bash
#
#  ble_xip実機crash再現調査（非公開作業記録/20260709-ble-bt4-connection/
#  crash-evidence/crash-20260710-0300.md）の再現試行で作成。
#
#  CP2102N RTSパルスで「真のPOWERONリセット」をかけ、以後のUART出力を
#  1行ごとにリセットからの経過秒（float、[t.tt]形式）付きで記録する。
#  既存のflash_and_capture_uart.shとの違い：
#    - フラッシュ書込みは行わない（既に書込み済みのイメージへのリセットのみ）。
#    - 行ごとのタイムスタンプを付けるため、出力が「何秒目で止まったか」
#      （＝ハング/クラッシュのタイミング特定）を正確に追える。
#    - リセット直前に残留バッファ（stale bytes）を読み捨てて明示的に記録する。
#      pyserialでポートをopenする際（dtr=False/rts=False指定）にそれ自体が
#      EN相当のリセットを誘発することがあり（本スクリプトの開発時に確認）、
#      毎回ほぼ同一内容のstaleバッファが出ることがある。これはUARTの実際の
#      クラッシュ兆候ではなくopen時の副作用なので、呼び出し側は
#      「=== STALE ===」ブロックをクラッシュ判定に使わないこと（本当の
#      観測対象は[t.tt]付きの行のみ）。
#
#  使い方: esp/boot/uart_capture_timestamped.sh [capture_sec] [outfile] [UART_PORT]
#
#  出力フォーマット: 1行ごとに "[経過秒] repr(bytes)" 。BT-3ループの
#  "BT-3 t=Ns" 行の連続性を見れば、クラッシュ/ハングで出力が途切れた
#  タイミングが秒単位で分かる。
#
set -u
SEC="${1:-30}"
OUT="${2:-/tmp/uart_capture_timestamped_$(date +%Y%m%d_%H%M%S).txt}"
UART_PORT="${3:-/dev/serial/by-id/usb-Silicon_Labs_CP2102N_USB_to_UART_Bridge_Controller_b62c67d92285ec11a108012c19c2d21c-if00-port0}"
#  採取ログの伏字化（2026-08-07・P-2）。repo root は台本冒頭で 1 度だけ解決する。
#    解決できなければ**採取を始めない**（既定の $OUT が /tmp である点に注意——
#    repo 外でも伏字化は効く。redact_secrets.sh はパスを問わない）。
. "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
if [ -z "$PY" ]; then
    echo "esptool用python venvが見つかりません" >&2
    exit 1
fi

"$PY" - "$UART_PORT" "$SEC" "$OUT" << 'PYEOF'
import serial, time, sys
port, sec, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
ser = serial.Serial()
ser.port = port
ser.baudrate = 115200
ser.timeout = 0.05
ser.dtr = False
ser.rts = False
ser.open()
time.sleep(0.1)
stale = ser.read(100000)
ser.setRTS(True)     # CP2102N RTS -> EN。H->Lパルスで真のPOWERONリセット
time.sleep(0.15)
ser.setRTS(False)
t_reset = time.time()
end = t_reset + sec
buf = b''
with open(out, 'w') as f:
    if stale:
        f.write("=== STALE (open時の副作用。クラッシュ判定に使わないこと) %d bytes ===\n" % len(stale))
        f.write(repr(stale) + "\n=== END STALE ===\n")
    while time.time() < end:
        d = ser.read(4096)
        if d:
            now = time.time() - t_reset
            buf += d
            while b'\n' in buf:
                line, buf = buf.split(b'\n', 1)
                f.write("[%.3f] %r\n" % (now, line))
                f.flush()
ser.close()
print("captured, see %s" % out)
PYEOF
