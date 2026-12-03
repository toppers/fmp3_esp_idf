#!/bin/bash
#
#  FMP3機能テスト(fmp3_core/test配下)を CMake でビルドし QEMU(esp32s3)で
#  一括実行して TTSP_RESULT を集計する。
#
#  これは既存 scripts/run_tests.sh（classic = configure.rb + Makefile）の
#    CMake 版である。classic は無改変で残し、本スクリプトを別途用意する
#    （課題A1 の最終 gate: classic 最後の .trb 利用者＝テストスイートを CMake 化）。
#
#  - 対象/分類ロジックは run_tests.sh と同一に保つ:
#      test_dlynse(実機専用)を除く test_*.c を対象、
#      test_cpuexc[N] は共通 cfg（test_cpuexc.cfg）を CMakeLists 側で解決、
#      "not necessary" は SKIP、無出力/ハングは INCOMPLETE、DONE は成功扱い。
#  - 2026-08-01：fmp3/test_ovr/test_*.c（repo-local override 側のテスト。現状 test_ipmmask の
#    み）も対象に加えた。IPM マスクの実ハード適用検証（非公開作業記録/20260720-s3-vpri-ipm-mask/
#    design.md §6.1）で、classic 全廃（同日）まで scripts/run_tests.sh 経由でのみ走っており、
#    以来 CMake テスト基盤には未移行のまま宙に浮いていた。
#  - ビルドは fmp3/test_cmake/CMakeLists.txt を fresh build dir で configure+build し
#    plain fmp ELF（SRAM ld）を作る。run_qemu.sh で UART 採取。
#
#  使い方: scripts/run_tests_cmake.sh [テスト名...]   (省略時は全件)
#
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
CAPTURE_SEC="${CAPTURE_SEC:-15}"

TOOLCHAIN_BIN="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin 2>/dev/null | sort | tail -1)"
[ -n "$TOOLCHAIN_BIN" ] || { echo "xtensa-esp-elfツールチェーンが見つかりません"; exit 1; }
export PATH="$TOOLCHAIN_BIN:$PATH"

: "${SOURCE_DATE_EPOCH:=1500000000}"
export SOURCE_DATE_EPOCH

OUTDIR="$REPO/build/tests_cmake"
mkdir -p "$OUTDIR"
RESULTS="$OUTDIR/results.txt"
: > "$RESULTS"

#  BL-D-1 提案2: PASS 以外の qemu_out.txt は次回実行で上書きされる前に退避する
#  （非公開作業記録/20260814-bld1-qemu-incomplete/README.md 4節・4-1）。
#  直近 PRESERVE_KEEP 回分だけ残すローテーション式（無限に溜まらない設計）。
#  置き場は既存の非追跡領域 build/tests_cmake/ 配下（.gitignore の build/ で除外済み）。
PRESERVE_DIR="$OUTDIR/preserved_logs"
PRESERVE_KEEP="${PRESERVE_KEEP:-5}"
mkdir -p "$PRESERVE_DIR"

preserve_qemu_log() {
    #  引数: テスト名, 判定結果, 元ログのパス
    local test_name="$1" result_name="$2" src="$3"
    local dest_dir="$PRESERVE_DIR/$test_name"
    mkdir -p "$dest_dir"
    local stamp
    stamp="$(date -u +%Y%m%dT%H%M%S.%N)"
    cp -- "$src" "$dest_dir/${stamp}_${result_name}.qemu_out.txt" 2>/dev/null || true
    #  ファイル名先頭がタイムスタンプなので、ソート順=時系列順。
    #  直近 PRESERVE_KEEP 件を残し、それより古いものを削除する。
    local files=("$dest_dir"/*.qemu_out.txt)
    local n=${#files[@]}
    if [ "$n" -gt "$PRESERVE_KEEP" ]; then
        local remove=$((n - PRESERVE_KEEP))
        printf '%s\n' "${files[@]}" | sort | head -n "$remove" | while IFS= read -r old; do
            rm -f -- "$old"
        done
    fi
}

if [ $# -gt 0 ]; then
    TESTS="$*"
else
    #  対象一覧の定義は scripts/test_list.sh の 1 箇所（Q2 条件4・2026-08-07）。
    #  ここに同じロジックを書き写すと「走る集合」と「数える集合」がずれる。
    TESTS=$(bash "$REPO/scripts/test_list.sh") \
        || { echo "run_tests_cmake: 中止 — 対象一覧の取得に失敗" >&2; exit 1; }
fi

pass=0; fail=0; incomplete=0; builderr=0; skip=0; done_cnt=0

for t in $TESTS; do
    dir="$OUTDIR/$t"
    rm -rf "$dir"
    #  fresh CMake configure + build（fmp3/test_cmake/ 外部コンシューマ、plain fmp ELF）
    cmake -S "$REPO/fmp3/test_cmake" -B "$dir" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-xtensa-esp32s3.cmake" \
        -DTEST_NAME="$t" > "$dir.configure.log" 2>&1 \
        && cmake --build "$dir" > "$dir.build.log" 2>&1
    if [ ! -x "$dir/fmp" ]; then
        echo "$t: BUILD_ERROR" | tee -a "$RESULTS"
        builderr=$((builderr+1)); continue
    fi
    "$REPO/scripts/run_qemu.sh" "$dir/fmp" "$CAPTURE_SEC" > "$dir.qemu_out.txt" 2>&1
    result=$(grep -o "TTSP_RESULT: [A-Z]*" "$dir.qemu_out.txt" | head -1 | awk '{print $2}')
    if [ -z "${result:-}" ] && grep -q "not necessary" "$dir.qemu_out.txt"; then
        result=SKIP
    fi
    case "${result:-}" in
        PASS) echo "$t: PASS" | tee -a "$RESULTS"; pass=$((pass+1)) ;;
        FAIL) echo "$t: FAIL" | tee -a "$RESULTS"; fail=$((fail+1)) ;;
        SKIP) echo "$t: SKIP (対象外)" | tee -a "$RESULTS"; skip=$((skip+1)) ;;
        DONE) echo "$t: DONE (完走)" | tee -a "$RESULTS"; done_cnt=$((done_cnt+1)) ;;
        *)    echo "$t: INCOMPLETE" | tee -a "$RESULTS"; incomplete=$((incomplete+1)) ;;
    esac
    #  PASS以外は次回同名テスト実行時の上書きに備えて退避しておく（提案2）。
    if [ "${result:-}" != "PASS" ]; then
        preserve_qemu_log "$t" "${result:-INCOMPLETE}" "$dir.qemu_out.txt"
    fi
done

echo "==== 集計 ====" | tee -a "$RESULTS"
echo "PASS=$pass DONE=$done_cnt FAIL=$fail INCOMPLETE=$incomplete BUILD_ERROR=$builderr SKIP=$skip" | tee -a "$RESULTS"
