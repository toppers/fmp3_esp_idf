#!/bin/bash
#  seam-S3(LX6/classic) 3イメージ flash + RTS リセットキャプチャ。
#  flash_seam_s3_esp32.sh(旧, uhubctl前提でこのPCでは動かない/hub port番号も
#  現行のAcroname USBHub3c割当と不整合)の代替。電源断(POWERON)は行わず、
#  scripts/flash_esp32_wroverkit.sh と同じRTSパルスでリセットする方式
#  (classic-seam-s3-spike HANDOFF.md「実機デバッグの要点」に準拠)。
#  書込み前に必ずMAC照合。他機材には一切触れない。
#
#  2026-08-01: RSH-A10ハブ換装後、Core BasicはFTDI Dual RS232経由ではなく
#  内蔵CH9102(1a86)のUSBシリアルとして見える。PORT_BYID/EXPECT_MACを
#  現物確認(esptool --chip esp32 chip-id、read-only)で更新した。
#  旧値(FTDI port0 / xx:xx:xx:xx:83:7c)は現ハブ構成には存在しない。
#
#  使い方: flash_seam_s3_lx6_esp32.sh <bootloader.bin> <partition-table.bin> <app_xip.bin> [採取秒数(既定12)]
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -eu
#  2026-08-15: PORT_BYID/EXPECT_MAC をenvで上書き可能にした（既定は不変＝従来の
#  主検証個体 xx:xx:xx:xx:5c:64）。Core Basic の別個体（例 xx:xx:xx:xx:ca:44、
#  rev v3.1、CH34x アダプタ usb-1a86_USB_Single_Serial_5B21222745-if00）を使うため。
#  上書きは**必ず両方**を明示すること——片方だけ変えると「別の板を掴んだまま
#  MAC 照合が通らず止まる」か、最悪「照合したつもりで別個体へ焼く」に化ける。
#  MAC 照合そのものは fail-closed のまま（一致しなければ書込みへ進まない）。
PORT_BYID="${PORT_BYID:-/dev/serial/by-id/usb-1a86_USB_Single_Serial_5478006184-if00}"
EXPECT_MAC="${EXPECT_MAC:-$(dut_mac 5c64)}"
#  2026-08-08: BAUD_FLASH をenvで上書き可能にした（既定は不変・921600）。
#  921600でのwrite_flashが"Packet content transfer stopped"で連続失敗した
#  実例（Core Basic、USBリンクの高速側が不安定だった）があり、
#  BAUD_FLASH=115200 bash flash_seam_s3_lx6_esp32.sh ... で回避できる。
BAUD_FLASH="${BAUD_FLASH:-921600}"
BAUD_CONSOLE=115200

BL="${1:?bootloader.binを指定してください}"
PT="${2:?partition-table.binを指定してください}"
APP="${3:?app_xip.binを指定してください}"
CAPTURE_SEC="${4:-12}"

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
[ -x "$PY" ] || { echo "esptool用Python venvが見つかりません"; exit 1; }

#  採取ログの伏字化（2026-08-07・P-2）。5093c5ff が記録したとおり、従来は
#    UARTキャプチャをstdoutにしか出しておらず伏字化トラップの対象が無かった
#    （呼出し側の `cmd > out.log` は台本内変数を経由しないので保護できない）。
#    ⇒ 台本自身が $OUT を持ち、そこへも書く（trap で保護できる）。
#    stdout はライブ監視用として維持するが、**永続化するなら $OUT を使うこと**。
OUT="${OUT:-/tmp/flash_seam_s3_lx6_esp32_$(date +%Y%m%d_%H%M%S).txt}"
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/redact_on_exit.sh"
trap 'redact_on_exit' EXIT

echo "[flash_seam_s3_lx6] /dev/serial/by-id/ の確認:"
ls -la /dev/serial/by-id/
[ -e "$PORT_BYID" ] || { echo "FTDI UARTポートが見つかりません: $PORT_BYID"; exit 1; }

echo "[flash_seam_s3_lx6] MAC照合..."
got=$("$PY" -m esptool --chip esp32 --port "$PORT_BYID" --before default_reset read_mac 2>/dev/null | grep -aoiE '([0-9a-f]{2}:){5}[0-9a-f]{2}' | head -1 | tr A-F a-f)
[ "$got" = "$EXPECT_MAC" ] || { echo "MAC不一致 got=$got expect=$EXPECT_MAC — 中断"; exit 1; }
echo "MAC OK ($got)"

echo "[flash_seam_s3_lx6] 書込み: bootloader@0x1000 ptable@0x8000 app@0x10000 ..."
"$PY" -m esptool --chip esp32 --port "$PORT_BYID" --baud "$BAUD_FLASH" \
    --before default_reset --after no_reset \
    write_flash --flash_mode dio --flash_size 4MB --flash_freq 40m \
    0x1000 "$BL" 0x8000 "$PT" 0x10000 "$APP"

echo "[flash_seam_s3_lx6] リセット＆UARTキャプチャ（${CAPTURE_SEC}秒、$BAUD_CONSOLE bps）..."
"$PY" - "$PORT_BYID" "$BAUD_CONSOLE" "$CAPTURE_SEC" "$OUT" <<'EOF'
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
echo "[flash_seam_s3_lx6] ==== キャプチャ終了（伏字化済みコピー: $OUT） ===="
