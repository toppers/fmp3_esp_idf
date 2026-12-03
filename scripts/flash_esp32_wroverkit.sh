#!/bin/bash
# [DEPRECATED 2026-07-16] Direct Boot XIP は seam 一本化に伴い退役。標準は build_seam_*/flash_seam_s3_lx6_esp32.sh。ロールバック用に残置。
#
#  無印ESP32実機（ESP-WROVER-KIT、ESP32-D0WDQ6 rev v1.0、4MB flash、
#  XTAL 40MHz）へFMP3のELFを書き込み、リセット後のUART出力を採取する。
#
#  [2026-07-14新規] 非公開作業記録/20260714-esp32-classic-hw-bringup/ で使用。
#  QEMU用 scripts/run_qemu_esp32.sh の実機版。
#
#  ポート：FTDI FT2232HS（WROVER-KITオンボード）の if01-port0（UART側）。
#    esptool書込みとコンソールは同一ポートのため、書込み完了後に
#    ポートを開き直してキャプチャする（競合させない）。
#    if00-port0（JTAG側）は使用しない。
#  【絶対禁止】/dev/ttyACM1（ESP32-C3）には一切アクセスしない。
#
#  イメージ配置：QEMU PoCと同じくapp.binをオフセット0x1000へ配置
#  （無印ESP32のROMは2nd-stageブートローダを0x1000から読む。
#   design.md(20260713-esp32-classic-poc) §7の実測結果）。
#
#  使い方: scripts/flash_esp32_wroverkit.sh <ELFファイル> [採取秒数(既定10)]
#          scripts/flash_esp32_wroverkit.sh --capture-only [採取秒数(既定10)]
#
set -eu

PORT_BYID="/dev/serial/by-id/usb-FTDI_Dual_RS232-HS-if01-port0"
BAUD_FLASH=921600
BAUD_CONSOLE=115200

CAPTURE_ONLY=0
if [ "${1:-}" = "--capture-only" ]; then
    CAPTURE_ONLY=1
    shift
    CAPTURE_SEC="${1:-10}"
else
    ELF="${1:?ELFファイルを指定してください}"
    CAPTURE_SEC="${2:-10}"
fi

ESPTOOL_PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
[ -x "$ESPTOOL_PY" ] || { echo "esptool用Python venvが見つかりません"; exit 1; }

#  書込み前にFTDIポートの存在を必ず確認する（運用ルール）
echo "[flash_esp32_wroverkit] /dev/serial/by-id/ の確認:"
ls -la /dev/serial/by-id/
[ -e "$PORT_BYID" ] || { echo "FTDI UARTポートが見つかりません: $PORT_BYID"; exit 1; }

#  採取ログの伏字化（2026-08-07・P-2）。従来はUARTキャプチャをstdoutにしか
#    出しておらず伏字化トラップの対象が無かった（呼出し側の `cmd > out.log` は
#    台本内変数を経由しないので保護できない）。⇒ 台本自身が $OUT を持つ。
#    stdout はライブ監視用として維持するが、**永続化するなら $OUT を使うこと**。
#    WORKDIR は --capture-only でも無条件に作る（未使用でも rm -rf は無害。
#      条件分岐の内側にだけ trap があると capture-only 時に伏字化されない穴になる）。
WORKDIR="$(mktemp -d)"
OUT="${OUT:-/tmp/flash_esp32_wroverkit_$(date +%Y%m%d_%H%M%S).txt}"
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/../esp/boot/redact_on_exit.sh"
_cleanup_and_redact() {
    local rc=$?
    set +e
    rm -rf "$WORKDIR" 2>/dev/null
    ( exit "$rc" )
    redact_on_exit
    local final=$?
    exit "$final"
}
trap '_cleanup_and_redact' EXIT

if [ "$CAPTURE_ONLY" -eq 0 ]; then
    [ -f "$ELF" ] || { echo "ELFが見つかりません: $ELF"; exit 1; }

    echo "[flash_esp32_wroverkit] ELF -> app.bin変換（esptool image形式、実機flash 4MB）..."
    "$ESPTOOL_PY" -m esptool --chip esp32 elf2image \
        --flash_mode dio --flash_size 4MB --flash_freq 40m \
        -o "$WORKDIR/app.bin" "$ELF"

    echo "[flash_esp32_wroverkit] image_info（イメージ形式検証）..."
    "$ESPTOOL_PY" -m esptool --chip esp32 image_info "$WORKDIR/app.bin" || true

    echo "[flash_esp32_wroverkit] 実機へ書込み（0x1000、$BAUD_FLASH bps）..."
    "$ESPTOOL_PY" -m esptool --chip esp32 --port "$PORT_BYID" --baud "$BAUD_FLASH" \
        --before default_reset --after no_reset \
        write_flash 0x1000 "$WORKDIR/app.bin"
fi

#  キャプチャ：pyserialでポートを開き、RTSパルスで意図的にリセットして
#  ROMブートログの先頭からappの出力までを採取する。
#  （FT2232の自動リセット回路：RTSアサート+DTRデアサートでENがLowになる）
echo "[flash_esp32_wroverkit] リセット＆UARTキャプチャ（${CAPTURE_SEC}秒、$BAUD_CONSOLE bps）..."
"$ESPTOOL_PY" - "$PORT_BYID" "$BAUD_CONSOLE" "$CAPTURE_SEC" "$OUT" <<'EOF'
import sys, time, serial

port, baud, sec, out = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
s = serial.Serial(port, baud, timeout=0.2)
# ハードリセット：EN Low（RTSアサート・DTRデアサート）→ EN High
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
echo "[flash_esp32_wroverkit] ==== キャプチャ終了（伏字化済みコピー: $OUT） ===="
