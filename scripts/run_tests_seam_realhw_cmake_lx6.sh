#!/bin/bash
#
#  FMP3 機能テスト(test/配下 test_*.c 全件)を **seam 実機の無印 ESP32(LX6)** で一括実行する。
#
#  2026-07-30 新規。#45 の D-3(52 件スイート)を LX6 で回すためのランナー。
#  手本は動いている S3 版 `run_tests_seam_realhw_cmake_s3_4a58.sh`(判定ロジックは**同一**)。
#  記録が「LX6 のランナーは現ツリーで壊れている」と書いていたが、実際には
#    **07-20 の classic 全廃で削除されており存在しなかった**(実測)。よって新規に書いた。
#
#  判定は S3 版・classic 版 `scripts/run_tests.sh` と同一:
#    TTSP_RESULT: PASS/FAIL/DONE をそのまま採用
#    TTSP_RESULT 無し かつ "not necessary" -> SKIP
#    それ以外(無出力・ハング等) -> INCOMPLETE
#    ビルド失敗 -> BUILD_ERROR / 書込み失敗 -> FLASH_ERROR
#  fail-closed は S3 版と同じ 3 点を維持する: rc / 生成物の有無 / **mtime**。
#
#  LX6 と S3 の違い(ここを間違えると起動しない):
#    - bootloader は **0x1000**(S3 は 0x0)
#    - bootloader/ptable は **esp/boot/seam_s3/**(これが LX6 用。`seam_s3_lx7/` は S3 用)
#    - flash 引数は **dio / 4MB / 40m**(既存 LX6 手順に合わせる)
#    - toolchain は cmake/toolchain-xtensa-esp32.cmake、A1_CHIP=esp32
#
#  安全側の作法(緩めない):
#    - **DUT_MAC と PORT は明示指定を要求する**(既定を持たない)。
#      理由: LX6 は複数個体が同じバスに挿さっており、**実験中の個体を巻き込むと
#      その実験が壊れる**(2026-07-30 に lock n=5 を走らせている最中だった)。
#    - **allowlist にある MAC のみ**受け付ける(`非公開作業記録/20260729-lx6-dhcp/run.sh` と同じ集合)。
#    - **MAC 照合は起動時に 1 回**(by-id 固定ポートなので同一個体)。
#
#  使い方:
#    DUT_MAC=xx:xx:xx:xx:ca:44 \
#    PORT=/dev/serial/by-id/usb-1a86_USB_Single_Serial_5B21222745-if00 \
#    OUTDIR=build/lx6-52 [SEC=10] [BAUD=460800] [TESTS='test_int1 test_sem1'] \
#      bash scripts/run_tests_seam_realhw_cmake_lx6.sh
#
#    DRYRUN=1 … 前提だけ点検してボードに触らずに終わる
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../esp/boot/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u

REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd -P)}"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
OUTDIR="${OUTDIR:?usage: DUT_MAC=… PORT=… OUTDIR=<dir> bash scripts/run_tests_seam_realhw_cmake_lx6.sh}"
SEC="${SEC:-10}"
BAUD="${BAUD:-460800}"
DRYRUN="${DRYRUN:-0}"
#  採取ログの伏字化（2026-08-07・P-2）。$OUTDIR 配下に UART 生ログを書くので
#    esp/boot/flash_and_capture_*.sh 9 本と同じトラップを持たせる。
#    repo root は台本冒頭で 1 度だけ解決する。解決できなければ**採取を始めない**。
. "$REPO/esp/boot/redact_on_exit.sh"
trap 'redact_on_exit' EXIT

#  allowlist(`非公開作業記録/20260729-lx6-dhcp/run.sh` と同じ集合。個体の素性はそちらのコメント参照)
ALLOWED_MACS="$(dut_mac 5c64) $(dut_mac 20a0) $(dut_mac ca44) $(dut_mac 3048) $(dut_mac 30d8) $(dut_mac 80f8) $(dut_mac 837c) $(dut_mac 1354)"
DUT_MAC="${DUT_MAC:?DUT_MAC を明示すること(既定は持たない。実験中の個体を巻き込まないため)}"
PORT="${PORT:?PORT を by-id で明示すること(ttyACM 番号は禁止)}"
case " $ALLOWED_MACS " in
    *" $DUT_MAC "*) ;;
    *) echo "中止: DUT_MAC=$DUT_MAC は allowlist に無い。何もしていない" >&2; exit 1 ;;
esac
case "$PORT" in
    /dev/serial/by-id/*) ;;
    *) echo "中止: PORT は /dev/serial/by-id/… で指定すること(番号は個体を同定できない)" >&2; exit 1 ;;
esac

#  LX6 用の bootloader / partition-table
BL="$REPO/esp/boot/seam_s3/build/bootloader/bootloader.bin"
PT="$REPO/esp/boot/seam_s3/build/partition_table/partition-table.bin"
BUILDDIR="$REPO/build/seam_cmake_realhw_lx6"
APPBIN="$BUILDDIR/xip/app_xip.bin"
PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"

[ -x "$PY" ] || { echo "idf5.5 python(esptool)が見つかりません"; exit 1; }
[ -e "$PORT" ] || { echo "LX6 の by-id が現れていない: $PORT"; exit 1; }
[ -f "$BL" ] && [ -f "$PT" ] || { echo "LX6 seam bootloader/ptable missing: $BL / $PT"; exit 1; }

#  ---- CMake seam ビルド環境(preset seam-lx6-smp の environment を写す) ----
XBIN="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin 2>/dev/null | sort | tail -1)"
[ -n "$XBIN" ] || { echo "xtensa-esp-elf(esp-14) が見つかりません"; exit 1; }
export PATH="$XBIN:$PATH"
export SOURCE_DATE_EPOCH=1500000000
export LC_ALL=en_US.UTF-8

if [ "$DRYRUN" = "1" ]; then
    echo "DRYRUN=1: 前提 OK(port=$PORT / mac=$DUT_MAC / BL=$BL)。ボードには触れていない"
    exit 0
fi

mkdir -p "$OUTDIR/uart"; RESULTS="$OUTDIR/results.txt"; : > "$RESULTS"

#  ---- MAC 照合(fail-closed。起動時に 1 回) ----
got=$("$PY" -m esptool --chip esp32 --port "$PORT" --before default_reset read_mac 2>/dev/null \
      | grep -aoiE '([0-9a-f]{2}:){5}[0-9a-f]{2}' | head -1 | tr 'A-F' 'a-f')
[ "$got" = "$DUT_MAC" ] || { echo "MAC 不一致 got=$got expect=$DUT_MAC — 中断"; exit 1; }
echo "MAC OK ($got)  port=$PORT  builder=CMake seam (LX6)" | tee -a "$RESULTS"

#  ---- bootloader / partition-table は全テスト共通。最初に 1 回だけ書く(0x1000) ----
"$PY" -m esptool --chip esp32 --port "$PORT" --baud "$BAUD" --before default_reset --after no_reset \
      write_flash --flash_mode dio --flash_freq 40m --flash_size 4MB 0x1000 "$BL" 0x8000 "$PT" \
      > "$OUTDIR/uart/_bl.log" 2>&1 || { echo "bootloader/ptable 書込み失敗 — 中断"; exit 1; }
echo "bootloader@0x1000 / ptable@0x8000 written once" | tee -a "$RESULTS"

capture() { # $1=port $2=sec $3=out : RTS(EN) パルスでリセット
  python3 - "$1" "$2" "$3" << 'PYEOF'
import serial, time, sys
port, sec, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
ser = serial.Serial(); ser.port = port; ser.baudrate = 115200; ser.timeout = 0.05
#  DTR を下ろしてから RTS(EN) パルス。DTR assert のまま開くと IO0 Low で download mode に入る
ser.dtr = False; ser.rts = True; ser.open(); time.sleep(0.15); ser.reset_input_buffer()
ser.rts = False
t0 = time.time(); end = t0 + sec; buf = b''
with open(out, 'w') as f:
    while time.time() < end:
        d = ser.read(4096)
        if d:
            buf += d
            while b'\n' in buf:
                line, buf = buf.split(b'\n', 1)
                f.write(line.decode('utf-8', errors='replace') + "\n"); f.flush()
PYEOF
}

[ -n "${TESTS:-}" ] || TESTS=$(cd "$FMP3/test" && ls test_*.c | sed 's/\.c$//')
pass=0; fail=0; incomplete=0; builderr=0; skip=0; done_cnt=0; flasherr=0
for t in $TESTS; do
    log="$OUTDIR/uart/$t.txt"
    cfgname="$t"; case "$t" in test_cpuexc*) cfgname="test_cpuexc" ;; esac
    sec="$SEC"; case "$t" in test_dlynse) [ "$SEC" -lt 60 ] && sec=60 ;; esac

    #  fail-closed: rc と「app_xip.bin が今回生成されたか(mtime)」の両方を要求する
    stamp="$OUTDIR/uart/.stamp"; : > "$stamp"; sleep 0.05; rm -f "$APPBIN"
    {
      cmake -S "$REPO" -B "$BUILDDIR" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-xtensa-esp32.cmake" \
        -DA1_CHIP=esp32 -DA1_VARIANT=smp \
        -DA1_APP="$t" -DA1_APP_CFG="$cfgname" -DA1_PRC_NUM=2 \
      && cmake --build "$BUILDDIR"
    } > "$OUTDIR/uart/$t.build.log" 2>&1
    if [ ! -s "$APPBIN" ] || [ ! "$APPBIN" -nt "$stamp" ]; then
        echo "$t: BUILD_ERROR" | tee -a "$RESULTS"; builderr=$((builderr+1)); continue
    fi

    if ! "$PY" -m esptool --chip esp32 --port "$PORT" --baud "$BAUD" --before default_reset --after no_reset \
              write_flash --flash_mode dio --flash_freq 40m --flash_size 4MB 0x10000 "$APPBIN" \
              > "$OUTDIR/uart/$t.flash.log" 2>&1; then
        echo "$t: FLASH_ERROR" | tee -a "$RESULTS"; flasherr=$((flasherr+1)); continue
    fi
    capture "$PORT" "$sec" "$log" >> "$OUTDIR/uart/$t.flash.log" 2>&1

    result=$(grep -ao "TTSP_RESULT: [A-Z]*" "$log" | head -1 | awk '{print $2}')
    [ -z "${result:-}" ] && grep -qa "not necessary" "$log" && result=SKIP
    case "${result:-}" in
        PASS) echo "$t: PASS"|tee -a "$RESULTS"; pass=$((pass+1)) ;;
        FAIL) echo "$t: FAIL"|tee -a "$RESULTS"; fail=$((fail+1)) ;;
        SKIP) echo "$t: SKIP"|tee -a "$RESULTS"; skip=$((skip+1)) ;;
        DONE) echo "$t: DONE"|tee -a "$RESULTS"; done_cnt=$((done_cnt+1)) ;;
        *)    echo "$t: INCOMPLETE"|tee -a "$RESULTS"; incomplete=$((incomplete+1)) ;;
    esac
done
echo "PASS=$pass DONE=$done_cnt FAIL=$fail INCOMPLETE=$incomplete BUILD_ERROR=$builderr SKIP=$skip FLASH_ERROR=$flasherr" | tee -a "$RESULTS"
