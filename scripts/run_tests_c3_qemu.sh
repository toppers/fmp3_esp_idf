#!/usr/bin/env bash
#
#  ESP32-C3: FMP3 機能テストを QEMU（Espressif fork の esp32c3 マシン）で回す
#
#  型: scripts/run_tests_cmake.sh（S3/QEMU 版）。判定ロジックは同じ
#  （TTSP_RESULT を拾い、PASS/FAIL/SKIP/DONE/INCOMPLETE へ分類する）。
#
#  C3 固有の違い:
#    - 像は ELF ではなく **Direct Boot のフラッシュイメージ**（fmp_flash.bin）。
#      QEMU の esp32c3 マシンは -kernel での ELF 直ロードに対応しない。
#    - `-DESP32C3_QEMU=ON` で建てる（TOPPERS_USE_QEMU＝セミホスティング終了、
#      コンソールが UART0）。これが無いと QEMU が自力で終わらず、
#      全件 INCOMPLETE になる。
#    - **QEMU の esp32c3 モデルには穴がある**（後述）。実機と食い違ったら
#      まず QEMU を疑うこと。
#
#  実測済みの QEMU の穴（2026-09-23）:
#    - FROM_CPU_n ソフトウェア割込みが配送されない。`ras_int()` が効かず、
#      test_int1 は QEMU では最初の check point で止まるが、**同じ像が
#      実機では 8/8 PASS する**（非公開作業記録/20260923-c3-plan/stage4/）。
#    - INTR_STATUS レジスタが未実装（asp3 の intmtx_kernel_impl.h が
#      コメントで申告済み）。
#
#  使い方:
#    bash scripts/run_tests_c3_qemu.sh              # 全件
#    bash scripts/run_tests_c3_qemu.sh test_int1    # 名指し
#
set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
OUTDIR="${OUTDIR:-$REPO/build/tests_c3_qemu}"
CAPTURE_SEC="${CAPTURE_SEC:-30}"
RESULTS="$OUTDIR/results.txt"

export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin:$PATH"
QEMU="$(ls -d "$HOME"/tools/espressif/tools/qemu-riscv32/*/qemu/bin/qemu-system-riscv32 2>/dev/null | sort -V | tail -1)"
[ -n "$QEMU" ] || { echo "run_tests_c3_qemu: Espressif QEMU(riscv32) が無い。"\
"idf_tools.py install qemu-riscv32 を先に実行すること" >&2; exit 1; }
"$QEMU" -machine help 2>/dev/null | /usr/bin/grep -q "^esp32c3 " \
    || { echo "run_tests_c3_qemu: この QEMU は esp32c3 マシンを持たない: $QEMU" >&2; exit 1; }

mkdir -p "$OUTDIR"
: > "$RESULTS"
echo "qemu: $QEMU" | tee -a "$RESULTS"

if [ $# -gt 0 ]; then
    TESTS="$*"
else
    #  対象一覧の定義は scripts/test_list.sh の 1 箇所（走る集合と数える集合を
    #  ずらさないため。CLAUDE.md「件数の正本は生成物」）。
    TESTS=$(bash "$REPO/scripts/test_list.sh") \
        || { echo "run_tests_c3_qemu: 中止 — 対象一覧の取得に失敗" >&2; exit 1; }
fi

pass=0; fail=0; incomplete=0; builderr=0; skip=0; done_cnt=0; smp=0

for t in $TESTS; do
    dir="$OUTDIR/$t"
    rm -rf "$dir"
    #  test_ovr 配下のテストは APPDIR を切り替える（test_list.sh は両方を混ぜて返す）
    appdir=test
    [ -f "$REPO/fmp3/test_ovr/$t.c" ] && appdir=test_ovr
    cmake -S "$REPO" -B "$dir" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-riscv-esp32c3.cmake" \
        -DA1_CHIP=esp32c3 -DESP32C3_QEMU=ON \
        -DA1_C3_APPDIR="$appdir" -DA1_C3_APP="$t" > "$dir.configure.log" 2>&1 \
        && cmake --build "$dir" > "$dir.build.log" 2>&1
    if [ ! -f "$dir/fmp_flash.bin" ]; then
        #  2 プロセッサ前提のテスト（CLS_ALL_PRC2 等）は C3（単一コア）では
        #  そもそも cfg が通らない。単一コアの C6 でも同じなので、
        #  BUILD_ERROR とは別の枠で数える（失敗ではなく対象外）。
        if /usr/bin/grep -qE "CLS_ALL_PRC2|PRC2" "$dir.configure.log" "$dir.build.log" 2>/dev/null; then
            echo "$t: SMP_ONLY (2 コア前提・対象外)" | tee -a "$RESULTS"
            smp=$((smp+1)); continue
        fi
        echo "$t: BUILD_ERROR" | tee -a "$RESULTS"
        builderr=$((builderr+1)); continue
    fi
    timeout "$CAPTURE_SEC" "$QEMU" -nographic -machine esp32c3 \
        -drive file="$dir/fmp_flash.bin",if=mtd,format=raw -semihosting \
        > "$dir.qemu_out.txt" 2>&1
    result=$(/usr/bin/grep -ao "TTSP_RESULT: [A-Z]*" "$dir.qemu_out.txt" | head -1 | /usr/bin/awk '{print $2}')
    if [ -z "${result:-}" ] && /usr/bin/grep -qa "not necessary" "$dir.qemu_out.txt"; then
        result=SKIP
    fi
    case "${result:-}" in
        PASS) echo "$t: PASS" | tee -a "$RESULTS"; pass=$((pass+1)) ;;
        FAIL) echo "$t: FAIL" | tee -a "$RESULTS"; fail=$((fail+1)) ;;
        SKIP) echo "$t: SKIP (対象外)" | tee -a "$RESULTS"; skip=$((skip+1)) ;;
        DONE) echo "$t: DONE (完走)" | tee -a "$RESULTS"; done_cnt=$((done_cnt+1)) ;;
        *)    echo "$t: INCOMPLETE" | tee -a "$RESULTS"; incomplete=$((incomplete+1)) ;;
    esac
done

echo "==== 集計 ====" | tee -a "$RESULTS"
echo "PASS=$pass DONE=$done_cnt FAIL=$fail INCOMPLETE=$incomplete BUILD_ERROR=$builderr SKIP=$skip SMP_ONLY=$smp" | tee -a "$RESULTS"
echo "（対象 $(echo $TESTS | wc -w) 件 / 記録 $RESULTS）" | tee -a "$RESULTS"
