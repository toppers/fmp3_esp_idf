#!/bin/bash
#
#  ESP32-P4（M5Stamp ESP32P4）実機で FMP3 の test/ を走らせる runner
#  =================================================================
#  ESP32-P4 統合 段2（2026-08-14）。判定基準: 非公開作業記録/20260814-p4-stage2/AC.md AC-6
#
#  上流（svn `tools/fmp_loader/run_fmp_test.sh`）との関係:
#    - **判定規則はそのまま写した**（同 :50-54）。マーカーの優先順位も同じである。
#      FAIL > PASS > DONE > SKIP > NO_MARKER。
#    - **書込み先の決め方だけが違う**。上流は `/dev/ttyACM0` を直書きしており
#      （上流 README が「注意」と警告している）、複数の板を挿したこの PC では
#      別の板を焼く。本版は esp/boot/flash_and_capture_p4_usj.sh 経由で
#      **焼く前に MAC を照合し、違えば書かずに落ちる**。
#    - ビルドは CMake（本 repo の正準）。fmp_loader は svn からバイト同一で
#      取り込んだ IDF プロジェクトで、libfmp3.a だけが本 repo 産である。
#
#  使い方:
#    bash scripts/run_tests_p4_realhw.sh                 # 既定の 52 件（svn 実績と同じ集合）
#    bash scripts/run_tests_p4_realhw.sh test_int1 test_mtrans2
#    PRC=1 bash scripts/run_tests_p4_realhw.sh test_task1
#  環境変数:
#    PRC        プロセッサ数（既定 2 ＝ svn 実績と同じ条件）
#    OUTDIR     ログの出力先（既定 build/p4-realhw）
#    CAPT       1 件あたりの採取上限秒（既定 90。上流と同じ）
#    REPEAT     各テストの実行回数（既定 1。mtrans2 の canary 用）
#    BOARD      ボード（既定 m5stamp_esp32p4 | unit_poe_p4 | tab5）… 段E/段T1 で追加
#    DUT        書込み先の板（既定 m5stamp | poep4 | tab5）… 段E/段T1 で追加
#               **BOARD と DUT は別物**（前者はビルド時のボードマクロ、
#               後者は焼く相手）。取り違えを見えるようにするため両方を表示する。
#
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"; cd "$REPO" || exit 1

PRC="${PRC:-2}"
BOARD="${BOARD:-m5stamp_esp32p4}"
DUT="${DUT:-m5stamp}"
OUTDIR="${OUTDIR:-$REPO/build/p4-realhw}"
CAPT="${CAPT:-90}"
REPEAT="${REPEAT:-1}"
LIST="$REPO/scripts/p4_test_list_svn52.txt"
PROJ="$REPO/fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_loader"

say() { echo "[P4-TEST] $*"; }
die() { echo "中止: $*" >&2; exit 1; }

[ -f "$LIST" ] || die "テスト一覧が無い: $LIST"
[ -d "$PROJ" ] || die "fmp_loader が無い: $PROJ"
command -v idf.py >/dev/null || die "idf.py が無い。先に . esp-idf/export.sh すること
  export IDF_PATH=$REPO/esp-idf; export IDF_TOOLS_PATH=\$HOME/tools/espressif; . \$IDF_PATH/export.sh"

#  対象の決定。引数が無ければ一覧の全件。
if [ "$#" -gt 0 ]; then
    TESTS="$*"
else
    TESTS="$(grep -v '^#' "$LIST" | awk 'NF{print $1}')"
fi
NT=$(echo "$TESTS" | wc -w)
[ "$NT" -gt 0 ] || die "対象が 0 件"

mkdir -p "$OUTDIR" || die "出力先を作れない: $OUTDIR"
SUM="$OUTDIR/summary.txt"; : > "$SUM"

say "対象 $NT 件 / PRC_NUM=$PRC / BOARD=$BOARD / DUT=$DUT / 採取上限 ${CAPT}s / 繰り返し $REPEAT"
say "ログ: $OUTDIR"

for t in $TESTS; do
  [ -f "$REPO/fmp3/fmp3_core/test/$t.c" ] || { printf '%-16s %s\n' "$t" "NO_SOURCE" | tee -a "$SUM"; continue; }
  for ((k=1; k<=REPEAT; k++)); do
    tag="$t"; [ "$REPEAT" -gt 1 ] && tag="$t#$k"
    L="$OUTDIR/$t.$k.log"
    B="$OUTDIR/$t.$k.build.log"

    #  1) ビルド（libfmp3.a は build_fmp3_lib.sh が CMake で作り直す）
    #
    #  重要: fmp3_build を先に消すこと（上流 run_fmp_test.sh:28 も同じ）。
    #    main/CMakeLists.txt:41-46 の add_custom_command は OUTPUT=libfmp3.a に
    #    DEPENDS を持たないので、**ファイルが在るだけで「最新」と見なされる**。
    #    消さないと前のテストの libfmp3.a がそのまま焼かれ、判定は
    #    「NO_MARKER が並ぶ」という**もっともらしい嘘**になる（2026-08-14 実際に踏んだ）。
    rm -rf "$PROJ/fmp3_build"
    ( cd "$PROJ" && FMP_APPNAME="$t" FMP_APP=test PRC_NUM="$PRC" FMP_BOARD="$BOARD" idf.py build ) >"$B" 2>&1
    if [ $? -ne 0 ]; then
        printf '%-16s %s\n' "$tag" "BUILD_FAIL" | tee -a "$SUM"; continue
    fi
    #  重要: 「頼んだアプリが実際に入ったか」を build ログで確かめる（上の罠の再発防止）。
    #    build_fmp3_lib.sh が最後に "app=<name>[<kind>]" を出す。
    if ! grep -q "app=$t\[" "$B"; then
        printf '%-16s %s\n' "$tag" "WRONG_APP" | tee -a "$SUM"; continue
    fi

    #  2) 書込み＋採取（MAC 照合は台本の中で fail-closed）
    PROJ="$PROJ" OUT="$L" CAPTURE_SEC="$CAPT" DUT="$DUT" \
        bash "$REPO/esp/boot/flash_and_capture_p4_usj.sh" >"$OUTDIR/$t.$k.flash.log" 2>&1
    if [ $? -ne 0 ]; then
        printf '%-16s %s\n' "$tag" "FLASH_FAIL" | tee -a "$SUM"; continue
    fi

    #  3) 判定（上流 run_fmp_test.sh:49-54 と同じ規則・同じ順序）
    C=$(sed 's/\x1b\[[0-9;]*m//g' "$L" | tr -d '\0')
    if   echo "$C" | grep -qaE "TTSP_RESULT: FAIL|## Unexpected|## Assertion|## Internal"; then R=FAIL
    elif echo "$C" | grep -qaE "TTSP_RESULT: PASS|All check points passed";              then R=PASS
    elif echo "$C" | grep -qa  "TTSP_RESULT: DONE";                                      then R=DONE
    elif echo "$C" | grep -qa  "This test program is not necessary";                     then R=SKIP
    else R=NO_MARKER; fi
    printf '%-16s %s\n' "$tag" "$R" | tee -a "$SUM"
  done
done

echo "=== summary ==="; cat "$SUM"
echo "PASS=$(grep -cE ' PASS$' "$SUM") DONE=$(grep -cE ' DONE$' "$SUM") SKIP=$(grep -cE ' SKIP$' "$SUM") FAIL=$(grep -cE ' FAIL$' "$SUM") OTHER=$(grep -cE 'NO_MARKER|BUILD_FAIL|FLASH_FAIL|NO_SOURCE|WRONG_APP' "$SUM")"
#  走った件数と数えた件数がずれていないことを見せる（分類の取りこぼしを検出する）
echo "行数=$(wc -l < "$SUM") 内訳合計=$(( $(grep -cE ' PASS$' "$SUM") + $(grep -cE ' DONE$' "$SUM") + $(grep -cE ' SKIP$' "$SUM") + $(grep -cE ' FAIL$' "$SUM") + $(grep -cE 'NO_MARKER|BUILD_FAIL|FLASH_FAIL|NO_SOURCE|WRONG_APP' "$SUM") ))"

#  svn 実績との突き合わせ（期待値は書き換えない。食い違いを**見せる**だけ）
if [ "$#" -eq 0 ] && [ "$REPEAT" -eq 1 ]; then
    echo "=== svn 実績との差（左=svn / 右=今回）==="
    n=0
    while read -r name exp; do
        case "$name" in ''|'#'*) continue;; esac
        got=$(awk -v n="$name" '$1==n{print $2}' "$SUM")
        if [ "$got" != "$exp" ]; then echo "  $name: $exp -> ${got:-（未実行）}"; n=$((n+1)); fi
    done < "$LIST"
    echo "食い違い $n 件"
fi
