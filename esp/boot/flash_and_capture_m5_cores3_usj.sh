#!/bin/bash
#
#  CoreS3 へ seam-s3-m5（表示スモーク）を焼いて、USB-Serial-JTAG コンソールを採取する。
#
#  なぜ新設したか（2026-07-30）:
#    既存の `flash_and_capture_m5_cores3_s5.sh` 等は
#      - 観測を **外部 CP2102（serial 0001）** に依存（この PC には無い個体）
#      - ハブ制御が **Acroname 専用**（`~/bin/usbhub3c_ctl.py`。この PC には無い）
#    で動かない。本スクリプトは
#      - コンソールを **USJ（書込みと同じポート）** から採る（golden の `A1_CONSOLE_USJ=ON` と整合）
#      - ハブは **uhubctl** を read-only で撮るだけ（電源は操作しない）
#    に置き換えたもの。判定の型（MAC 照合・Hash verify 3 回・指紋 4 値）は踏襲する。
#
#  使い方:
#    bash esp/boot/flash_and_capture_m5_cores3_usj.sh
#    APP=build/seam-s3-m5/xip/app_xip.bin CAPTURE_SEC=40 OUT=build/m5-smoke.log bash …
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
APP_SHA="${APP_SHA:-}"                 # 空なら照合しない（既定は下で golden を引く）
#  板の指紋（2026-11-17 追加。Cardputer ADV は FP_MFR=c8 FP_DEV=4017 FLASH_SIZE=8MB）。
#  既定は従来どおり CoreS3 の値（46/4018/16MB/3.3V）。FLASH_SIZE は write_flash にも渡す。
FP_MFR="${FP_MFR:-46}"
FP_DEV="${FP_DEV:-4018}"
FLASH_SIZE="${FLASH_SIZE:-16MB}"
FP_VOLT="${FP_VOLT:-3.3V}"
CAPTURE_SEC="${CAPTURE_SEC:-40}"
OUT="${OUT:-$REPO/build/m5-usj-capture.log}"
#  採取ログの伏字化（秘密がログに焼かれるのを止める。scripts/redact_secrets.sh）
#  repo root は台本冒頭で 1 度だけ解決する。解決できなければ**採取を始めない**。
#    トラップから `|| true` と `>/dev/null 2>&1` を外した（fail-open だった。
#    詳細と失敗経路 2 つは esp/boot/redact_on_exit.sh の冒頭に書いてある）。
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

#  被験の sha を golden と照合する（fail-closed。空なら CMakePresets から引く）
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

#  ハブの状態（read-only。電源は操作しない）
if command -v uhubctl >/dev/null; then
    say "---- uhubctl（焼く前）----"; uhubctl 2>&1 | /usr/bin/grep -E 'hub 1-|Port' | sed 's/^/    /'
fi

#  指紋 4 値（焼く前）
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
    [ "${m:-}" = "$FP_MFR" ] && [ "${d:-}" = "$FP_DEV" ] && [ "${z:-}" = "$FLASH_SIZE" ] && [ "${v:-}" = "$FP_VOLT" ]
}
fp_ok "$FP0" || die "指紋が正常時($FP_MFR/$FP_DEV/$FLASH_SIZE/$FP_VOLT)と違う。焼かない"
say "指紋 健全（$FP_MFR/$FP_DEV/$FLASH_SIZE/$FP_VOLT）"

if [ "$DRYRUN" = "1" ]; then say "DRYRUN=1: 点検のみ。書込みも採取もしていない"; exit 0; fi

# ---------------------------------------------------------------- 1. 書込み
say "==== 1. 書込み（BL@0x0 / PT@0x8000 / app@0x10000）===="
FL="$(mktemp)"
"$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --baud 921600 --after watchdog_reset \
    write_flash --flash_mode dio --flash_freq 80m --flash_size "$FLASH_SIZE" \
    0x0 "$BL" 0x8000 "$PT" 0x10000 "$APP" > "$FL" 2>&1
RC=$?
tail -5 "$FL" | sed 's/^/    /'
[ "$RC" -eq 0 ] || die "write_flash が失敗（rc=$RC・$FL）"
N="$(/usr/bin/grep -c 'Hash of data verified' "$FL")"
[ "$N" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $N）＝書込みが健全でない"
say "書込み OK（Hash of data verified × $N）"

# ---------------------------------------------------------------- 2. 採取（USJ）
say "==== 2. コンソール採取（USJ・${CAPTURE_SEC}s）===="
#  watchdog_reset で USB が張り直されるので、by-id が戻るのを待つ
for _ in $(seq 1 20); do [ -e "$DUT_PORT" ] && break; sleep 1; done
[ -e "$DUT_PORT" ] || die "リセット後に by-id が戻らない（$DUT_PORT）"
sleep 1
PORT="$DUT_PORT" OUTF="$OUT" SEC="$CAPTURE_SEC" python3 - <<'PY'
import os, sys, time, serial
port, outf, sec = os.environ["PORT"], os.environ["OUTF"], float(os.environ["SEC"])
ser = serial.Serial(); ser.port = port; ser.baudrate = 115200; ser.timeout = 0.05
ser.dtr = False; ser.rts = False
ser.open()
end = time.time() + sec; buf = b""
with open(outf, "w") as f:
    while time.time() < end:
        d = ser.read(4096)
        if d:
            buf += d
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                f.write(line.decode("utf-8", errors="replace") + "\n"); f.flush()
ser.close()
PY
say "採取 $(wc -c < "$OUT") バイト -> $OUT"

# ---------------------------------------------------------------- 3. 事後
say "==== 3. 事後（指紋・ハブ）===="
if command -v uhubctl >/dev/null; then
    say "---- uhubctl（焼いた後）----"; uhubctl 2>&1 | /usr/bin/grep -E 'hub 1-|Port' | sed 's/^/    /'
fi
#  2026-07-31 追加: **事後の指紋を実際に撮る**。
#  節の見出しは最初から「事後（指紋・ハブ）」だったが、指紋を撮るコードが無かった
#   ＝ run 前後で 4 値を撮るという規則（引き継ぎ 9 §2-3）が**片側しか実装されていなかった**。
#  CoreS3 は通算 13 回壊れており、**採取中に壊れた run のデータを健全として扱わない**ために要る。
#  止め方: 指紋が崩れていたら **rc=2 で終わる**（ログは残す＝解析はできる）。
say "---- 指紋（焼いた後・read-only）----"
FP1="$("$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --no-stub --after no_reset flash_id 2>&1)" || FP1="(flash_id に失敗＝DUT が応答しない)"
printf '%s\n' "$FP1" | /usr/bin/grep -aE 'Manufacturer|Device|Detected flash size|Flash voltage' | sed 's/^/    /'
say "先頭 20 行:"; head -20 "$OUT" | sed 's/^/    /'
if fp_ok "$FP1"; then
    say "指紋 健全（焼く前後とも $FP_MFR/$FP_DEV/$FLASH_SIZE/$FP_VOLT）"
else
    echo "" >&2
    echo "事後の指紋が異常（採取中に DUT が壊れた可能性）。この run のデータを健全として扱わないこと。" >&2
    echo "  ログは残してある: $OUT" >&2
    exit 2
fi
