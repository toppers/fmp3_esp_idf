#!/bin/bash
#
#  CoreS3 へ焼いて USB-Serial-JTAG コンソールを採取し、**採取中にホストから
#  同じ tty へデータを注入する**（Arduino T1.5 = Serial RX の実機判定用）。
#
#  なぜ新設したか（2026-08-14・A-5）:
#    `flash_and_capture_m5_cores3_usj.sh` は **読み専用**の採取台本である。
#    Serial RX は「ホストが実データを書き、ターゲットが読めるか」でしか
#    判定できないので、**書ける採取台本**が要る。既存台本は無改変のまま残す
#    （読み専用であることがあの台本の性質であり、そこへ書込みを足すと
#      これまでの採取の意味が変わる）。
#    点検の型（MAC 照合・APP_SHA 照合・Hash verify 3 回・指紋 4 値・
#    redact の EXIT ガード）は**そのまま写した**。
#
#  注入の作法:
#    probe が出すマーカー行を採取ループが見つけた時点で書く（時刻ではなく
#    **相手の状態**で駆動する）。マーカーと払い出す中身は
#    `非公開作業記録/20260814-arduino-t15-serial-rx/AC.md` §4 が正本。
#      "[ARD] X 注入1 を待つ" -> INJ1（16B）
#      "[ARD] X 注入2 を待つ" -> INJ2A（16B）, 200ms 後に INJ2B（16B）
#    各マーカーにつき **1 回だけ**注入する（同じ行が echo で戻ってきても
#    二度撃たない＝注入回数そのものが判定の一部だから）。
#
#  使い方:
#    APP=build/ard-a4a5/xip/app_xip.bin APP_SHA=<sha256> CAPTURE_SEC=240 \
#      OUT=build/rx.log bash esp/boot/flash_and_capture_m5_cores3_usj_rxinject.sh
#    DRYRUN=1 …   焼かずに点検だけ
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"; REPO="$(cd "$REPO/.." && pwd -P)"; cd "$REPO" || exit 1

DUT_MAC="${DUT_MAC:-$(dut_mac 7384)}"
DUT_PORT="${DUT_PORT:-/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(dut_mac_uc 7384)-if00}"
BL="${BL:-$REPO/esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin}"
PT="${PT:-$REPO/esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin}"
APP="${APP:-$REPO/build/seam-s3-m5/xip/app_xip.bin}"
APP_SHA="${APP_SHA:-}"                 # 空なら seam-s3-m5 の golden を引く（fail-closed）
CAPTURE_SEC="${CAPTURE_SEC:-240}"
OUT="${OUT:-$REPO/build/m5-usj-rxinject.log}"
#  注入するバイト列（AC.md §4 の固定値。秘密は含まない）
INJ1="${INJ1:-T15-RX-012345678}"
INJ2A="${INJ2A:-T15-RX-AAAAAAAAA}"
INJ2B="${INJ2B:-T15-RX-BBBBBBBBB}"
MARK1="${MARK1:-[ARD] X 注入1 を待つ}"
MARK2="${MARK2:-[ARD] X 注入2 を待つ}"
#  採取ログの伏字化（fail-closed。既存台本と同じ EXIT ガード）
. "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT
DRYRUN="${DRYRUN:-0}"

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
say() { echo "[M5] $*"; }
die() { echo "" >&2; echo "中止: $*" >&2; exit 1; }

# ---------------------------------------------------------------- 0. 点検
say "==== 0. 焼く前の点検（ボードにはまだ触れない）===="
[ -n "$PY" ] || die "esptool 用 python が無い"
for f in "$BL" "$PT" "$APP"; do [ -f "$f" ] || die "イメージが無い: $f"; done
[ -e "$DUT_PORT" ] || die "DUT の by-id が無い: $DUT_PORT"

if [ -z "$APP_SHA" ]; then
    g="$(python3 "$REPO/scripts/golden_from_presets.py" seam-s3-m5)"
    APP_SHA="$g"
fi
[ -n "$APP_SHA" ] || die "APP_SHA が空。焼く前に確定させること（照合したつもりを作らない）"
s="$(sha256sum "$APP" | cut -d' ' -f1)"
[ "$s" = "$APP_SHA" ] || die "app の sha256 が違う
  期待 $APP_SHA
  実測 $s"
say "app OK: $s"

if command -v uhubctl >/dev/null; then
    say "---- uhubctl（焼く前）----"; uhubctl 2>&1 | /usr/bin/grep -E 'hub 1-|Port' | sed 's/^/    /'
fi

say "---- 指紋（焼く前・read-only）----"
FP0="$("$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --no-stub --after no_reset flash_id 2>&1)" \
    || die "flash_id に失敗（DUT が応答しない）"
echo "$FP0" | /usr/bin/grep -iE "MAC:|Manufacturer|Device:|Detected flash size|voltage" | sed 's/^/    /'
echo "$FP0" | /usr/bin/grep -qi "MAC: *$DUT_MAC" || die "MAC が一致しない。書込みを中止した
  期待 $DUT_MAC（別の板を掴んでいる可能性がある）"
fp_ok() {  # $1=flash_id の出力
    m="$(echo "$1" | /usr/bin/grep -oiE 'Manufacturer: *[0-9a-f]+' | /usr/bin/grep -oE '[0-9a-f]+$' | head -1)"
    d="$(echo "$1" | /usr/bin/grep -oiE 'Device: *[0-9a-f]+'       | /usr/bin/grep -oE '[0-9a-f]+$' | head -1)"
    z="$(echo "$1" | /usr/bin/grep -oiE 'Detected flash size: *[0-9]+MB' | /usr/bin/grep -oiE '[0-9]+MB' | head -1)"
    v="$(echo "$1" | /usr/bin/grep -oE '[0-9.]+V' | head -1)"
    [ "${m:-}" = "46" ] && [ "${d:-}" = "4018" ] && [ "${z:-}" = "16MB" ] && [ "${v:-}" = "3.3V" ]
}
fp_ok "$FP0" || die "指紋が正常時(46/4018/16MB/3.3V)と違う。焼かない"
say "指紋 健全（46/4018/16MB/3.3V）"

if [ "$DRYRUN" = "1" ]; then say "DRYRUN=1: 点検のみ。書込みも採取もしていない"; exit 0; fi

# ---------------------------------------------------------------- 1. 書込み
say "==== 1. 書込み（BL@0x0 / PT@0x8000 / app@0x10000）===="
FL="$(mktemp)"
"$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --baud 921600 --after watchdog_reset \
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x0 "$BL" 0x8000 "$PT" 0x10000 "$APP" > "$FL" 2>&1
RC=$?
tail -5 "$FL" | sed 's/^/    /'
[ "$RC" -eq 0 ] || die "write_flash が失敗（rc=$RC・$FL）"
N="$(/usr/bin/grep -c 'Hash of data verified' "$FL")"
[ "$N" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $N）＝書込みが健全でない"
say "書込み OK（Hash of data verified x $N）"

# ---------------------------------------------------------------- 2. 採取＋注入（USJ）
say "==== 2. コンソール採取＋RX 注入（USJ・${CAPTURE_SEC}s）===="
for _ in $(seq 1 20); do [ -e "$DUT_PORT" ] && break; sleep 1; done
[ -e "$DUT_PORT" ] || die "リセット後に by-id が戻らない（$DUT_PORT）"
sleep 1
PORT="$DUT_PORT" OUTF="$OUT" SEC="$CAPTURE_SEC" \
INJ1="$INJ1" INJ2A="$INJ2A" INJ2B="$INJ2B" MARK1="$MARK1" MARK2="$MARK2" python3 - <<'PY'
import os, time, serial
port, outf, sec = os.environ["PORT"], os.environ["OUTF"], float(os.environ["SEC"])
inj1, inj2a, inj2b = os.environ["INJ1"], os.environ["INJ2A"], os.environ["INJ2B"]
mark1, mark2 = os.environ["MARK1"], os.environ["MARK2"]
ser = serial.Serial(); ser.port = port; ser.baudrate = 115200; ser.timeout = 0.05
ser.dtr = False; ser.rts = False
ser.open()
end = time.time() + sec; buf = b""
done1 = done2 = False          # 各マーカーにつき 1 回だけ注入する
def note(f, s):
    f.write("[HOST] " + s + "\n"); f.flush()
    print("[HOST] " + s, flush=True)
with open(outf, "w") as f:
    while time.time() < end:
        d = ser.read(4096)
        if d:
            buf += d
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", errors="replace")
                f.write(text + "\n"); f.flush()
                if (not done1) and (mark1 in text):
                    done1 = True
                    ser.write(inj1.encode("ascii")); ser.flush()
                    note(f, "注入1 を書いた（%d バイト）" % len(inj1))
                elif (not done2) and (mark2 in text):
                    done2 = True
                    ser.write(inj2a.encode("ascii")); ser.flush()
                    note(f, "注入2a を書いた（%d バイト）" % len(inj2a))
                    time.sleep(0.2)
                    ser.write(inj2b.encode("ascii")); ser.flush()
                    note(f, "注入2b を書いた（%d バイト）" % len(inj2b))
    note(f, "注入の実施: 1=%s 2=%s" % (done1, done2))
ser.close()
PY
say "採取 $(wc -c < "$OUT") バイト -> $OUT"

# ---------------------------------------------------------------- 3. 事後
say "==== 3. 事後（指紋・ハブ）===="
if command -v uhubctl >/dev/null; then
    say "---- uhubctl（焼いた後）----"; uhubctl 2>&1 | /usr/bin/grep -E 'hub 1-|Port' | sed 's/^/    /'
fi
say "---- 指紋（焼いた後・read-only）----"
FP1="$("$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --no-stub --after no_reset flash_id 2>&1)" || FP1="(flash_id に失敗＝DUT が応答しない)"
printf '%s\n' "$FP1" | /usr/bin/grep -aE 'Manufacturer|Device|Detected flash size|Flash voltage' | sed 's/^/    /'
say "先頭 20 行:"; head -20 "$OUT" | sed 's/^/    /'
if fp_ok "$FP1"; then
    say "指紋 健全（焼く前後とも 46/4018/16MB/3.3V）"
else
    echo "" >&2
    echo "事後の指紋が異常（採取中に DUT が壊れた可能性）。この run のデータを健全として扱わないこと。" >&2
    echo "  ログは残してある: $OUT" >&2
    exit 2
fi
