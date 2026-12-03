#!/bin/bash
#  M5Stamp-S3A（単一USBポート＝USJ、外付けUARTブリッジ無し）専用の
#  「フラッシュ書込み→esptool内蔵リセット→同一by-idパスの再オープンループで
#  キャプチャ」スクリプト。9.8で確立した手法をワンショット化したもの。
#  生DTR/RTSトグルは一切行わない（FORCE_DOWNLOAD_BOOTトラップ回避）。
#
#  使い方: flash_and_capture_singleport.sh <bin_path> <capture_sec> <outfile>
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
BIN="${1:?usage: flash_and_capture_singleport.sh <bin> <sec> <out>}"
SEC="${2:-40}"
OUT="${3:?need outfile}"
#  採取ログの伏字化（秘密がログに焼かれるのを止める。scripts/redact_secrets.sh）
#  repo root は台本冒頭で 1 度だけ解決する。解決できなければ**採取を始めない**。
#    トラップから `|| true` と `>/dev/null 2>&1` を外した（fail-open だった。
#    詳細と失敗経路 2 つは esp/boot/redact_on_exit.sh の冒頭に書いてある）。
. "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT
PORT="${PORT:-/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(dut_mac_uc 89e0)-if00}"

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"

echo "--- flash: $BIN -> $PORT (esptool --after watchdog_reset) ---"
"$PY" -m esptool --chip esp32s3 --port "$PORT" --baud 921600 --after watchdog_reset \
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x0 "$BIN"
RC=$?
if [ "$RC" -ne 0 ]; then
    echo "フラッシュ失敗 (rc=$RC)" >&2
    exit 1
fi
echo "--- reopen-loop capture ${SEC}s -> $OUT ---"
python3 - "$PORT" "$SEC" "$OUT" << 'PYEOF'
import serial, time, sys
port, sec, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
end = time.time() + sec
buf = b''
ser = None
first_open_ts = None
t0 = time.time()
while time.time() < end:
    if ser is None:
        try:
            ser = serial.Serial(port, 115200, timeout=0.2)
            if first_open_ts is None:
                first_open_ts = time.time()
        except OSError:
            ser = None
            time.sleep(0.05)
            continue
    try:
        d = ser.read(1024)
        if d:
            buf += d
    except OSError:
        try:
            ser.close()
        except Exception:
            pass
        ser = None
        time.sleep(0.05)
if ser is not None:
    try:
        ser.close()
    except Exception:
        pass
open(out, 'wb').write(buf)
delay = (first_open_ts - t0) if first_open_ts else -1
print("captured %d bytes (first successful reopen after %.2fs)" % (len(buf), delay))
PYEOF
