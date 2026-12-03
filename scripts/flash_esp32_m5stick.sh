#!/bin/bash
# [DEPRECATED 2026-07-16] Direct Boot XIP は seam 一本化に伴い退役。標準は build_seam_*/flash_seam_s3_lx6_esp32.sh。ロールバック用に残置。
#
#  無印ESP32実機（M5Stick、ESP32-PICO-D4 rev v1.1、Embedded Flash 4MB、PSRAM無し）
#  へFMP3のXIPマージ済みイメージ（xip_full.bin、絶対アドレス構成済みなので
#  0x0書込み）を書き込み、リセット後のUART出力を採取する。
#  scripts/flash_esp32_wroverkit.sh のM5Stick版。
#
#  [2026-07-15] 非公開作業記録/20260714-esp32-classic-wifi-bt/ W3継続セッションで
#  新規作成。前任がWROVER-KITを使っていたが、並行W2(BLE)エージェントが
#  使用中のため今回はM5Stickを使う（MAC xx:xx:xx:xx:13:54で確認済み）。
#
#  【絶対禁止】WROVER-KIT(/dev/ttyUSB1)・ESP32-C3×2・ESP32-C5#2・ESP32-C6には
#  一切アクセスしない。
#
#  使い方: scripts/flash_esp32_m5stick.sh <xip_full.binファイル> [採取秒数(既定10)]
#          scripts/flash_esp32_m5stick.sh --capture-only [採取秒数(既定10)]
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../esp/boot/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -eu
echo "[DEPRECATED] $(basename "$0"): Direct Boot XIP は seam 一本化(2026-07-16)に伴い退役。標準は esp/boot/build_seam_s3_*.sh / flash_seam_s3_lx6_esp32.sh。ロールバック用に残置。" >&2

PORT_BYID="/dev/serial/by-id/usb-Hades2001_M5stack_855257A803-if00-port0"
EXPECT_MAC="$(dut_mac 1354)"
BAUD_FLASH=921600
BAUD_CONSOLE=115200

CAPTURE_ONLY=0
if [ "${1:-}" = "--capture-only" ]; then
    CAPTURE_ONLY=1
    shift
    CAPTURE_SEC="${1:-10}"
else
    BIN="${1:?xip_full.binファイルを指定してください}"
    CAPTURE_SEC="${2:-10}"
fi

ESPTOOL_PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
[ -x "$ESPTOOL_PY" ] || { echo "esptool用Python venvが見つかりません"; exit 1; }

echo "[flash_esp32_m5stick] /dev/serial/by-id/ の確認:"
ls -la /dev/serial/by-id/
[ -e "$PORT_BYID" ] || { echo "M5Stickポートが見つかりません: $PORT_BYID"; exit 1; }

#  採取ログの伏字化（2026-08-07・P-2）。従来はUARTキャプチャをstdoutにしか
#    出しておらず伏字化トラップの対象が無かった（呼出し側の `cmd > out.log` は
#    台本内変数を経由しないので保護できない）。⇒ 台本自身が $OUT を持つ。
#    stdout はライブ監視用として維持するが、**永続化するなら $OUT を使うこと**。
OUT="${OUT:-/tmp/flash_esp32_m5stick_$(date +%Y%m%d_%H%M%S).txt}"
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/../esp/boot/redact_on_exit.sh"
trap 'redact_on_exit' EXIT

echo "[flash_esp32_m5stick] MAC照合..."
MAC_OUT="$("$ESPTOOL_PY" -m esptool --chip esp32 --port "$PORT_BYID" read_mac 2>&1)"
echo "$MAC_OUT" | grep -i "MAC:"
echo "$MAC_OUT" | grep -qi "$EXPECT_MAC" || { echo "MAC不一致！期待=$EXPECT_MAC。中止。"; exit 1; }
echo "[flash_esp32_m5stick] MAC照合OK ($EXPECT_MAC)"

if [ "$CAPTURE_ONLY" -eq 0 ]; then
    [ -f "$BIN" ] || { echo "イメージが見つかりません: $BIN"; exit 1; }
    echo "[flash_esp32_m5stick] 実機へ書込み（0x0、xip_full.bin、$BAUD_FLASH bps）..."
    "$ESPTOOL_PY" -m esptool --chip esp32 --port "$PORT_BYID" --baud "$BAUD_FLASH" \
        --before default_reset --after no_reset \
        write_flash 0x0 "$BIN"
fi

#  キャプチャ：pyserialでポートを開き、RTSパルスでリセットしてUART出力を採取。
#  Hades2001ブリッジはFTDI/CP2102N同様のDTR/RTS自動リセット回路を持つ想定。
echo "[flash_esp32_m5stick] リセット＆UARTキャプチャ（${CAPTURE_SEC}秒、$BAUD_CONSOLE bps）..."
"$ESPTOOL_PY" - "$PORT_BYID" "$BAUD_CONSOLE" "$CAPTURE_SEC" "$OUT" <<'EOF'
import sys, time, serial

port, baud, sec, out = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
s = serial.Serial(port, baud, timeout=0.2)
s.dtr = False
s.rts = True
time.sleep(0.1)
s.reset_input_buffer()
s.rts = False
deadline = time.monotonic() + sec
buf = b""
while time.monotonic() < deadline:
    buf += s.read(4096)
s.close()
text = buf.decode("utf-8", errors="replace")
sys.stdout.write(text)
with open(out, "w") as f:
    f.write(text)
EOF
echo ""
echo "[flash_esp32_m5stick] ==== キャプチャ終了（伏字化済みコピー: $OUT） ===="
