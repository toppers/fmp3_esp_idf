#!/bin/bash
# seam-S3 spike: flash real bootloader + ptable + FMP3 app image, then TRUE POWERON
# via uhubctl (port4=WROVER-KIT), capture UART. MAC-guarded.
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -eu
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
PORT="/dev/serial/by-id/usb-FTDI_Dual_RS232-HS-if01-port0"
EXPECT_MAC="$(dut_mac 837c)"
HUB_PORT=4
CAPTURE_SEC="${CAPTURE_SEC:-12}"
PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
ELF="${1:?fmp ELF}"; BL="${2:?bootloader.bin}"; PT="${3:?partition-table.bin}"
W="$(mktemp -d)"
#  採取ログの伏字化（2026-08-07・P-2）。従来はUARTキャプチャをstdoutにしか
#    出しておらず、伏字化トラップの対象がそもそも無かった（呼出し側の
#    `cmd > out.log` は台本内の変数を経由しないので保護できない）。
#    ⇒ 台本自身が $OUT を持ち、そこへも書く（trap で保護できる）。
#    stdout はライブ監視用として維持するが、**永続化するなら $OUT を使うこと**
#    （`cmd > out.log` は今後も無保護のまま——理由・記録は P-2 の RESULT.md）。
OUT="${OUT:-/tmp/flash_seam_s3_esp32_$(date +%Y%m%d_%H%M%S).txt}"
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/redact_on_exit.sh"
_cleanup_and_redact() {
    local rc=$?
    set +e
    rm -rf "$W" 2>/dev/null
    ( exit "$rc" )
    redact_on_exit
    local final=$?
    exit "$final"
}
trap '_cleanup_and_redact' EXIT

echo "== MAC guard =="
got=$("$PY" -m esptool --chip esp32 --port "$PORT" --before default_reset read_mac 2>/dev/null | grep -aoiE '([0-9a-f]{2}:){5}[0-9a-f]{2}' | head -1 | tr A-F a-f)
[ "$got" = "$EXPECT_MAC" ] || { echo "MAC mismatch got=$got expect=$EXPECT_MAC — ABORT"; exit 1; }
echo "MAC OK ($got)"

echo "== elf2image (all-SRAM app, entry=_start) =="
"$PY" -m esptool --chip esp32 elf2image --flash_mode dio --flash_size 4MB --flash_freq 40m -o "$W/app.bin" "$ELF"
"$PY" -m esptool --chip esp32 image_info "$W/app.bin" 2>/dev/null | grep -iE 'entry|segment' | head

echo "== write_flash: bootloader@0x1000 ptable@0x8000 app@0x10000 =="
"$PY" -m esptool --chip esp32 --port "$PORT" --baud 921600 --before default_reset --after no_reset \
  write_flash --flash_mode dio --flash_size 4MB --flash_freq 40m \
  0x1000 "$BL" 0x8000 "$PT" 0x10000 "$W/app.bin"

echo "== TRUE POWERON via uhubctl port $HUB_PORT (WROVER-KIT) =="
sudo uhubctl -a off -p "$HUB_PORT" -l 1-5 2>/dev/null || sudo uhubctl -a off -p "$HUB_PORT"
sleep 2
sudo uhubctl -a on -p "$HUB_PORT" -l 1-5 2>/dev/null || sudo uhubctl -a on -p "$HUB_PORT"

echo "== wait for port re-enumeration =="
for i in $(seq 1 30); do [ -e "$PORT" ] && break; sleep 0.5; done
[ -e "$PORT" ] || { echo "port did not re-enumerate"; exit 1; }
sleep 1

echo "== capture UART ${CAPTURE_SEC}s @115200 =="
"$PY" - "$PORT" 115200 "$CAPTURE_SEC" "$OUT" <<'PYEOF'
import sys, time, serial
port, baud, sec, out = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
s = serial.Serial(port, baud, timeout=0.2)
deadline = time.monotonic() + sec; buf = b""
while time.monotonic() < deadline: buf += s.read(4096)
s.close()
text = buf.decode("utf-8", errors="replace")
sys.stdout.write(text)
with open(out, "w") as f:
    f.write(text)
PYEOF
echo ""
echo "== done (伏字化済みコピー: $OUT) =="
