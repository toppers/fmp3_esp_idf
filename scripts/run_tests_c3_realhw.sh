#!/usr/bin/env bash
#
#  ESP32-C3: FMP3 機能テストを**実機**（M5Stamp-C3）で回す
#
#  型: scripts/run_tests_c3_qemu.sh（QEMU 版）と対。判定ロジックは同じで、
#  走らせる先だけが違う。QEMU 版と食い違ったら、どちらが嘘かを調べること
#  ——実測では QEMU の esp32c3 モデルに穴があり（FROM_CPU 割込みが配送
#  されない・INTR_STATUS 未実装）、**実機が正**だった例が 4 件ある。
#
#  1 本ごとに build -> flash(0x0) -> USJ 採取 -> TTSP_RESULT 判定。
#  書込みは esp/boot/flash_and_capture_c3_usj.sh（MAC 照合つき fail-closed）。
#
#  使い方:
#    bash scripts/run_tests_c3_realhw.sh            # 全件
#    bash scripts/run_tests_c3_realhw.sh test_int1  # 名指し
#
set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
OUTDIR="${OUTDIR:-$REPO/build/tests_c3_realhw}"
CAPTURE_SEC="${CAPTURE_SEC:-25}"
RESULTS="$OUTDIR/results.txt"

export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin:$PATH"

mkdir -p "$OUTDIR"
: > "$RESULTS"

if [ $# -gt 0 ]; then
    TESTS="$*"
else
    TESTS=$(bash "$REPO/scripts/test_list.sh") \
        || { echo "run_tests_c3_realhw: 中止 — 対象一覧の取得に失敗" >&2; exit 1; }
fi

pass=0; fail=0; incomplete=0; builderr=0; skip=0; done_cnt=0; smp=0

for t in $TESTS; do
    dir="$OUTDIR/$t"
    rm -rf "$dir"
    appdir=test
    [ -f "$REPO/fmp3/test_ovr/$t.c" ] && appdir=test_ovr
    cmake -S "$REPO" -B "$dir" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-riscv-esp32c3.cmake" \
        -DA1_CHIP=esp32c3 -DA1_C3_APPDIR="$appdir" -DA1_C3_APP="$t" \
        > "$dir.configure.log" 2>&1 \
        && cmake --build "$dir" > "$dir.build.log" 2>&1
    if [ ! -f "$dir/fmp_flash_min.bin" ]; then
        #  cfg が CLS_ALL_PRC2 等を要求するもの = 2 コア専用（対象外）
        if /usr/bin/grep -qE "CLS_ALL_PRC2|PRC2" "$dir.configure.log" "$dir.build.log" 2>/dev/null; then
            echo "$t: SMP_ONLY (2 コア前提・対象外)" | tee -a "$RESULTS"
            smp=$((smp+1)); continue
        fi
        echo "$t: BUILD_ERROR" | tee -a "$RESULTS"
        builderr=$((builderr+1)); continue
    fi
    IMG="$dir/fmp_flash_min.bin" OUT="$OUTDIR/$t.log" CAPTURE_SEC="$CAPTURE_SEC" \
        MARKERS='TTSP_RESULT|Unexpected|Guru' \
        bash "$REPO/esp/boot/flash_and_capture_c3_usj.sh" > "$dir.flash.log" 2>&1
    if [ $? -ne 0 ]; then
        echo "$t: FLASH_ERROR（$dir.flash.log）" | tee -a "$RESULTS"
        incomplete=$((incomplete+1)); continue
    fi
    result=$(/usr/bin/grep -ao "TTSP_RESULT: [A-Z]*" "$OUTDIR/$t.log" | head -1 | /usr/bin/awk '{print $2}')
    if [ -z "${result:-}" ] && /usr/bin/grep -qa "not necessary" "$OUTDIR/$t.log"; then
        result=SKIP
    fi
    #  ビルドは通るが本文が PRC2 を名指しするテスト（mact_tsk(.,2) 等）は、
    #  TMAX_PRCID=TNUM_PRCID=1 のため必ず E_ID になる。チップ非依存なので
    #  FAIL とは区別できるよう、判定材料をログへ残す（自動分類はしない——
    #  「E_ID が出たら 2 コア前提」と決め打つと、本物の E_ID バグを隠す）。
    note=""
    if [ "${result:-}" = "FAIL" ] && /usr/bin/grep -qa "Unexpected error E_ID" "$OUTDIR/$t.log"; then
        note="  <- E_ID。2 コア前提の本文かどうかを必ずソースで確かめること"
    fi
    case "${result:-}" in
        PASS) echo "$t: PASS" | tee -a "$RESULTS"; pass=$((pass+1)) ;;
        FAIL) echo "$t: FAIL$note" | tee -a "$RESULTS"; fail=$((fail+1)) ;;
        SKIP) echo "$t: SKIP (対象外)" | tee -a "$RESULTS"; skip=$((skip+1)) ;;
        DONE) echo "$t: DONE (完走)" | tee -a "$RESULTS"; done_cnt=$((done_cnt+1)) ;;
        *)    echo "$t: INCOMPLETE" | tee -a "$RESULTS"; incomplete=$((incomplete+1)) ;;
    esac
done

echo "==== 集計 ====" | tee -a "$RESULTS"
echo "PASS=$pass DONE=$done_cnt FAIL=$fail INCOMPLETE=$incomplete BUILD_ERROR=$builderr SKIP=$skip SMP_ONLY=$smp" | tee -a "$RESULTS"
echo "（対象 $(echo $TESTS | wc -w) 件 / 記録 $RESULTS）" | tee -a "$RESULTS"
