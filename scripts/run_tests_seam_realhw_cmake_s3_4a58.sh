#!/bin/bash
#
#  FMP3機能テスト(test/配下 test_*.c 全件=52件)を **seam実機** ESP32-S3-DevKitC-1
#  (Xtensa LX7 / MAC xx:xx:xx:xx:4a:58 / CP2102N UART) で一括実行する。
#  classic 版 run_tests_seam_realhw_s3_4a58.sh の CMake 版:
#    各テストの seam app_xip.bin を **CMake seam（app パラメタ化 A1_APP）** で
#    ビルドする（classic の build_seam_s3_smp_esp32s3.sh 依存を排除）。
#    CMake seam は classic build_seam とバイト同一（byte-identity 実証済、
#    非公開作業記録/20260720-fmp3-core-migration-followup/README.md）。F4/A3後・classic 全廃の前提。
#
#  判定は classic 版・scripts/run_tests.sh と同一:
#    TTSP_RESULT: PASS/FAIL/DONE をそのまま採用
#    TTSP_RESULT 無し かつ "not necessary" -> SKIP
#    それ以外(無出力・ハング等) -> INCOMPLETE
#    ビルド失敗 -> BUILD_ERROR / 書込み失敗 -> FLASH_ERROR
#  test_dlynse は掃引出力が長いので採取窓を自動的に max(SEC,60) へ延長する
#    （classic 既定 SEC=10/12 だと INCOMPLETE になる。README の運用メモ参照）。
#
#  使い方:
#    OUTDIR=<出力先> [SEC=<既定10>] [TESTS='test_xxx ...'] \
#      bash scripts/run_tests_seam_realhw_cmake_s3_4a58.sh
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../esp/boot/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="${REPO:-$(cd "$(dirname "$0")/.." && pwd -P)}"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
OUTDIR="${OUTDIR:?usage: OUTDIR=<dir> [TESTS='...'] bash scripts/run_tests_seam_realhw_cmake_s3_4a58.sh}"
SEC="${SEC:-10}"
#  採取ログの伏字化（2026-08-07・P-2）。$OUTDIR 配下に UART 生ログを書くので
#    esp/boot/flash_and_capture_*.sh 9 本と同じトラップを持たせる。
. "$REPO/esp/boot/redact_on_exit.sh"
trap 'redact_on_exit' EXIT
PORT="/dev/serial/by-id/usb-Silicon_Labs_CP2102N_USB_to_UART_Bridge_Controller_329919e92285ec11806cfe2b19c2d21c-if00-port0"
EXPECT_MAC="$(dut_mac 4a58)"
BL="$REPO/esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin"
PT="$REPO/esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin"
BUILDDIR="$REPO/build/seam_cmake_realhw"
APPBIN="$BUILDDIR/xip/app_xip.bin"
PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
[ -x "$PY" ] || { echo "idf5.5 python(esptool)が見つかりません"; exit 1; }
[ -e "$PORT" ] || { echo "S3 CP2102N port not found: $PORT"; exit 1; }
[ -f "$BL" ] && [ -f "$PT" ] || { echo "S3 seam bootloader/ptable missing: $BL / $PT"; exit 1; }

#  ---- CMake seam ビルド環境（preset seam-s3-smp の environment を写す） ----
XBIN="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin 2>/dev/null | sort | tail -1)"
[ -n "$XBIN" ] || { echo "xtensa-esp-elf(esp-14) が見つかりません"; exit 1; }
export PATH="$XBIN:$PATH"
export SOURCE_DATE_EPOCH=1500000000
export LC_ALL=en_US.UTF-8

mkdir -p "$OUTDIR/uart"; RESULTS="$OUTDIR/results.txt"; : > "$RESULTS"

#  ---- MAC 照合（起動時に1回。by-id 固定ポートなので同一個体） ----
got=$("$PY" -m esptool --chip esp32s3 --port "$PORT" --before default_reset read_mac 2>/dev/null \
      | grep -aoiE '([0-9a-f]{2}:){5}[0-9a-f]{2}' | head -1 | tr 'A-F' 'a-f')
[ "$got" = "$EXPECT_MAC" ] || { echo "MAC不一致 got=$got expect=$EXPECT_MAC — 中断"; exit 1; }
echo "MAC OK ($got)  port=$PORT  builder=CMake seam" | tee -a "$RESULTS"

#  ---- bootloader / partition-table は全テスト共通。最初に1回だけ書く ----
"$PY" -m esptool --chip esp32s3 --port "$PORT" --baud 921600 --before default_reset --after no_reset \
      write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x0 "$BL" 0x8000 "$PT" \
      > "$OUTDIR/uart/_bl.log" 2>&1 || { echo "bootloader/ptable 書込み失敗 — 中断"; exit 1; }
echo "bootloader@0x0 / ptable@0x8000 written once" | tee -a "$RESULTS"

capture() { # $1=port $2=sec $3=out : CP2102N RTS reset
  python3 - "$1" "$2" "$3" << 'PYEOF'
import serial, time, sys
port, sec, out = sys.argv[1], float(sys.argv[2]), sys.argv[3]
ser = serial.Serial(); ser.port = port; ser.baudrate = 115200; ser.timeout = 0.05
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
    #  test_cpuexc* は共有 cfg（app=test_cpuexcN・cfg=test_cpuexc）
    cfgname="$t"; case "$t" in test_cpuexc*) cfgname="test_cpuexc" ;; esac
    #  test_dlynse は掃引が長いので採取窓を延長
    sec="$SEC"; case "$t" in test_dlynse) [ "$SEC" -lt 60 ] && sec=60 ;; esac

    #  fail-closed: rc と「app_xip.bin が今回生成されたか(mtime)」の両方を要求する
    stamp="$OUTDIR/uart/.stamp"; : > "$stamp"; sleep 0.05; rm -f "$APPBIN"
    {
      cmake -S "$REPO" -B "$BUILDDIR" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-xtensa-esp32s3.cmake" \
        -DA1_CHIP=esp32s3 -DA1_VARIANT=smp \
        -DA1_APP="$t" -DA1_APP_CFG="$cfgname" -DA1_PRC_NUM=2 \
      && cmake --build "$BUILDDIR"
    } > "$OUTDIR/uart/$t.build.log" 2>&1
    if [ ! -s "$APPBIN" ] || [ ! "$APPBIN" -nt "$stamp" ]; then
        echo "$t: BUILD_ERROR" | tee -a "$RESULTS"; builderr=$((builderr+1)); continue
    fi

    if ! "$PY" -m esptool --chip esp32s3 --port "$PORT" --baud 921600 --before default_reset --after no_reset \
              write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB 0x10000 "$APPBIN" \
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
