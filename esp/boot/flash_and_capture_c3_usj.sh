#!/usr/bin/env bash
#
#  ESP32-C3（M5Stamp-C3）: Direct Boot イメージの書込みと USJ コンソール採取
#
#  型: esp/boot/flash_and_capture_c6_usj.sh。C3 固有の違いは 3 点。
#
#    (1) **Direct Boot**（seam ではない）。焼くのは 1 ファイルだけで、
#        flash 0x0 に置く。ROM が先頭 8 バイトのマジック 0xAEDB041D x2 を
#        見て、フラッシュ全体を MMU へ写し先頭 +8 へ飛ぶ。二段 bootloader も
#        partition table も要らない。C3 の seam はまだ存在しない（asp3 の C3 も
#        Direct Boot だけ）。
#    (2) **`--no-stub` 必須**。この個体では esptool の stub ローダが
#        Guru Meditation Error で落ちる（ローカルの機材台帳に記録）。
#    (3) UART ブリッジが無く、**USB-Serial/JTAG が書込みとコンソールを兼ねる**。
#        自前 pyserial で開くとリセットの USB 再列挙で取りこぼすため、
#        採取は esp_idf_monitor に任せる（C6/P4 と同じ理由）。
#
#  使い方:
#    IMG=build/c3-app/fmp_flash.bin bash esp/boot/flash_and_capture_c3_usj.sh
#
#  環境変数:
#    IMG          焼く Direct Boot イメージ（必須）
#    OUT          採取先（既定 build/c3-capture.log）
#    CAPTURE_SEC  採取の上限秒（既定 20）
#    MARKERS      早期終了する正規表現（既定は banner とタスク開始）
#    DRYRUN=1     焼かずに同定だけ（read-only）
#    NOFLASH=1    焼かずに採取だけ（既に焼いてある像を見る）
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
DUT_MAC="$(dut_mac c260)"
DUT_PORT="/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(dut_mac_uc c260)-if00"
IMG="${IMG:-}"
OUT="${OUT:-$REPO/build/c3-capture.log}"
CAPTURE_SEC="${CAPTURE_SEC:-20}"
MARKERS="${MARKERS:-TOPPERS/FMP3 Kernel|task started on prc}"
DRYRUN="${DRYRUN:-0}"
NOFLASH="${NOFLASH:-0}"

say() { echo "[c3] $*"; }
die() { echo "[c3] ERROR: $*" >&2; exit 1; }

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)"
[ -n "$PY" ] || PY="$(ls -d "$HOME"/.espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)"
[ -n "$PY" ] || die "esptool/monitor 用 python が無い"

[ -e "$DUT_PORT" ] || die "DUT が見えない: $DUT_PORT"

# ---------------------------------------------------------------- 1. 同定
say "==== 1. 同定（read-only）===="
FP="$("$PY" -m esptool --chip esp32c3 --port "$DUT_PORT" --no-stub --after no_reset flash_id 2>&1)" \
    || { echo "$FP" | tail -20 >&2; die "flash_id に失敗"; }
echo "$FP" | /usr/bin/grep -qi "MAC: ${DUT_MAC}" \
    || { echo "$FP" | /usr/bin/grep -i "MAC:" >&2; die "MAC が一致しない（期待 $DUT_MAC）＝別の板を掴んでいる"; }
#  --flash_size 4MB を固定するので、実機と食い違えば書込み配置が壊れる。
echo "$FP" | /usr/bin/grep -q "Detected flash size: 4MB" \
    || die "flash サイズが 4MB ではない（--flash_size 4MB を固定しているため中止）"
say "MAC OK: $DUT_MAC / ESP32-C3 / flash 4MB"
[ "$DRYRUN" = "1" ] && { say "DRYRUN=1 のため終了（何も焼いていない）"; exit 0; }

# ---------------------------------------------------------------- 2. 書込み
if [ "$NOFLASH" != "1" ]; then
    [ -n "$IMG" ] || die "IMG= を指定すること"
    [ -f "$IMG" ] || die "イメージが無い: $IMG"

    #  ★焼く前に「Direct Boot として起動しうる像か」を確かめる（fail-closed）。
    #  マジックが欠けた像を焼くと ROM が起動せず、しかもビルドは成功している
    #  ため原因が分かりにくい。実際に一度、ENTRY を変えた副作用で
    #  flash_header.o がリンクから外れ、マジックの無い 4MB 像ができた。
    MAGIC="$(xxd -p -l 8 "$IMG")"
    [ "$MAGIC" = "1d04dbae1d04dbae" ] \
        || die "先頭 8 バイトが Direct Boot マジックでない（実測 $MAGIC、期待 1d04dbae1d04dbae）"
    say "Direct Boot マジック OK"

    say "==== 2. 書込み（0x0 に $(basename "$IMG")）===="
    sha256sum "$IMG" | sed 's/^/    /'
    FL="$REPO/build/c3-flash.log"
    "$PY" -m esptool --chip esp32c3 --port "$DUT_PORT" --no-stub --baud 460800 \
          --before default_reset --after hard_reset write_flash \
          --flash_mode dio --flash_size 4MB --flash_freq 80m \
          0x0 "$IMG" >"$FL" 2>&1
    RC=$?
    [ "$RC" -eq 0 ] || { tail -30 "$FL" | sed 's/^/    /' >&2; die "flash が失敗（rc=$RC、$FL）"; }
    /usr/bin/grep -q "Hash of data verified" "$FL" \
        || die "Hash of data verified が出ていない＝書込みが健全でない（$FL）"
    say "書込み OK"
fi

# ---------------------------------------------------------------- 3. 採取
say "==== 3. 採取（最大 ${CAPTURE_SEC}s、マーカーで早期終了）===="
mkdir -p "$(dirname "$OUT")"
: > "$OUT"
( script -qfc "$PY -m esp_idf_monitor --port $DUT_PORT" /dev/null ) > "$OUT" 2>&1 &
SPID=$!
for ((i=0; i<CAPTURE_SEC; i++)); do
    sleep 1
    if /usr/bin/grep -qaE "$MARKERS" "$OUT" 2>/dev/null; then break; fi
    kill -0 "$SPID" 2>/dev/null || break
done
kill "$SPID" 2>/dev/null
pkill -f "esp_idf_monitor.*${DUT_PORT}" 2>/dev/null
sleep 1
sed -i 's/\x1b\[[0-9;]*m//g' "$OUT" 2>/dev/null
say "採取 $(wc -l < "$OUT") 行 -> $OUT"

#  像の同定を採取物の隣へ残す（後から「何を焼いた採取か」を自己証明できるように）
SHA="${OUT%.log}.sha.txt"
{
    echo "date: $(date -Is)"
    echo "port: $DUT_PORT"
    echo "mac:  $DUT_MAC"
    if [ "$NOFLASH" != "1" ]; then sha256sum "$IMG"; else echo "(NOFLASH=1: この run は焼いていない)"; fi
} > "$SHA"
say "同定 -> $SHA"
