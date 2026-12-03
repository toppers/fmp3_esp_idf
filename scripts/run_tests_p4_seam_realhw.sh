#!/bin/bash
#
#  ESP32-P4（M5Stamp ESP32P4）実機で FMP3 の test/ を **seam** で走らせる runner
#  ==========================================================================
#  ESP32-P4 統合 段5（2026-08-15）。判定基準: 非公開作業記録/20260815-p4-stage5/AC.md AC-2
#
#  方式(a) 版（scripts/run_tests_p4_realhw.sh）との関係:
#    - **あちらは無改変で残す**（段2/段3 の等価再現をいつでも再実行できるようにする。AC-2a）。
#    - **判定規則は同じ**（上流 run_fmp_test.sh:49-54 と同順）: FAIL > PASS > DONE > SKIP > NO_MARKER。
#    - 違うのは「何を焼くか」だけ:
#        方式(a): CMake が作った libfmp3.a を IDF アプリ fmp_loader へリンクし idf.py flash
#        seam   : CMake が作った esp_image（xip/app_xip.bin）を esptool で直接置く
#      焼く台本は共通（esp/boot/flash_and_capture_p4_usj.sh。SEAM=1 経路・MAC fail-closed）。
#
#  PRC 数について:
#    **段5 まで**: seam には core1 を起こす主体が無く PRC_NUM=1 固定だった。その結果
#      `CLS_PRC2` を使うテスト（test_mtrans* 等 15 件）は cfg 段階で建たず、
#      さらに 2 件（test_dcre1/2）が PRC=1 では成立せず FAIL になった（計 17 件）。
#    **段6（2026-08-15）以降**: esp/boot/seam_p4_core1.c が core1 を起こすので
#      **既定は PRC=2**。段5 の 1 コア実測を再現したいときは PRC=1 を明示する。
#    建たなかったものは黙って対象から外さず、BUILD_FAIL として**理由の行ごと記録する**。
#
#  使い方:
#    bash scripts/run_tests_p4_seam_realhw.sh                    # 既定の対象（下記）
#    bash scripts/run_tests_p4_seam_realhw.sh test_task1 test_sem1
#    BUILD_ONLY=1 bash scripts/run_tests_p4_seam_realhw.sh       # 焼かずに建つかだけ見る
#  環境変数:
#    PRC        プロセッサ数（既定 2＝段6 以降の seam SMP。段5 の再現は PRC=1）
#    OUTDIR     ログの出力先（既定 build/p4-seam-realhw）
#    BUILDDIR   ビルドディレクトリ（既定 build/p4-seam-test）
#               **build/seam-p4-smp は使わない**——preset の成果物であり
#               golden matrix が見る場所なので、runner が上書きしてはならない（AC-2e）
#    CAPT       1 件あたりの採取上限秒（既定 90）
#    REPEAT     各テストの実行回数（既定 1）
#    BUILD_ONLY 1 なら実機に触れない（分類だけ）
#
#  対象の既定値（**数を本文に書かない**。定義だけ書く）:
#    fmp3/fmp3_core/test/test_*.c の全件。`fmp3/test_ovr/` は含まない
#    （P4 の CMake 経路 A1_P4_APPDIR が受けないため。段3 §2-2 で実演済み）。
#
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"; cd "$REPO" || exit 1

PRC="${PRC:-2}"
OUTDIR="${OUTDIR:-$REPO/build/p4-seam-realhw}"
BUILDDIR="${BUILDDIR:-$REPO/build/p4-seam-test}"
CAPT="${CAPT:-90}"
REPEAT="${REPEAT:-1}"
BUILD_ONLY="${BUILD_ONLY:-0}"
#  C-3 項目3（2026-08-15）: PIE/HWLP A/B 用に、任意の追加 cmake -D を通す口。
#  既定は空文字列＝**既存の呼び出しは1バイトも挙動が変わらない**（後方互換）。
EXTRA_CMAKE_ARGS="${EXTRA_CMAKE_ARGS:-}"

say() { echo "[P4-SEAM-TEST] $*"; }
die() { echo "中止: $*" >&2; exit 1; }

#  preset の成果物を壊さない（AC-2e）
case "$BUILDDIR" in
    */build/seam-p4-smp|*/build/seam-p4-smp/) die "BUILDDIR に preset の成果物ディレクトリは使えない: $BUILDDIR" ;;
esac

TOOLCHAIN="$REPO/cmake/toolchain-riscv-esp32p4.cmake"
[ -f "$TOOLCHAIN" ] || die "toolchain が無い: $TOOLCHAIN"

#  preset と同じ環境に揃える（CMakePresets.json の seam-p4-smp の environment）
RISCV_BIN="${RISCV_BIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20241119/riscv32-esp-elf/bin}"
[ -d "$RISCV_BIN" ] || die "riscv ツールチェーンが無い: $RISCV_BIN"
export PATH="$RISCV_BIN:$PATH"
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1500000000}"
export LC_ALL="${LC_ALL:-en_US.UTF-8}"

#  対象の決定
if [ "$#" -gt 0 ]; then
    TESTS="$*"
else
    TESTS="$(ls "$REPO"/fmp3/fmp3_core/test/test_*.c | xargs -n1 basename | sed 's/\.c$//' | sort)"
fi
NT=$(echo "$TESTS" | wc -w)
[ "$NT" -gt 0 ] || die "対象が 0 件"

mkdir -p "$OUTDIR" || die "出力先を作れない: $OUTDIR"
SUM="$OUTDIR/summary.txt"; : > "$SUM"

say "対象 $NT 件 / seam / PRC_NUM=$PRC / 採取上限 ${CAPT}s / 繰り返し $REPEAT / BUILD_ONLY=$BUILD_ONLY"
say "ログ: $OUTDIR   ビルド: $BUILDDIR"

for t in $TESTS; do
  [ -f "$REPO/fmp3/fmp3_core/test/$t.c" ] || { printf '%-16s %s\n' "$t" "NO_SOURCE" | tee -a "$SUM"; continue; }
  for ((k=1; k<=REPEAT; k++)); do
    tag="$t"; [ "$REPEAT" -gt 1 ] && tag="$t#$k"
    L="$OUTDIR/$t.$k.log"
    B="$OUTDIR/$t.$k.build.log"

    #
    #  1) ビルド
    #
    #  **毎回まっさらから建てる**。理由は方式(a) 版 :75-79 に書いた罠と同型:
    #    アプリを差し替えたのに前の成果物がそのまま焼かれると、判定は
    #    「NO_MARKER が並ぶ」という**もっともらしい嘘**になる。
    #    seam では app_xip.bin という 1 ファイルが焼かれる対象なので、
    #    stale が残ると気付きにくい。消してから建てる。
    #
    rm -rf "$BUILDDIR"
    {
      cmake -S "$REPO" -B "$BUILDDIR" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
            -DA1_CHIP=esp32p4 -DA1_P4_SEAM=ON \
            -DA1_P4_PRC_NUM="$PRC" \
            -DA1_P4_APP="$t" -DA1_P4_APPDIR=test \
            $EXTRA_CMAKE_ARGS \
        && cmake --build "$BUILDDIR"
    } >"$B" 2>&1
    if [ $? -ne 0 ]; then
        #  なぜ建たなかったかを 1 行だけ添える（後から分類できるように）
        why="$(/usr/bin/grep -m1 -E "CLS_PRC[0-9]|E_RSATR|undeclared|error:|CMake Error" "$B" | cut -c1-110)"
        printf '%-16s %-10s %s\n' "$tag" "BUILD_FAIL" "$why" | tee -a "$SUM"
        continue
    fi
    APP="$BUILDDIR/xip/app_xip.bin"
    [ -f "$APP" ] || { printf '%-16s %s\n' "$tag" "NO_IMAGE" | tee -a "$SUM"; continue; }

    #  頼んだアプリが入っているかを **configure の出力**で確かめる（1 段目の関門）
    if ! /usr/bin/grep -q "a1-p4: .* app=$t " "$B"; then
        printf '%-16s %s\n' "$tag" "WRONG_APP_BUILD" | tee -a "$SUM"; continue
    fi

    if [ "$BUILD_ONLY" = "1" ]; then
        printf '%-16s %s\n' "$tag" "BUILD_OK" | tee -a "$SUM"; continue
    fi

    #
    #  2) 書込み＋採取（MAC 照合は台本の中で fail-closed）
    #
    SEAM=1 SEAM_APP="$APP" OUT="$L" CAPTURE_SEC="$CAPT" \
        bash "$REPO/esp/boot/flash_and_capture_p4_usj.sh" >"$OUTDIR/$t.$k.flash.log" 2>&1
    if [ $? -ne 0 ]; then
        printf '%-16s %s\n' "$tag" "FLASH_FAIL" | tee -a "$SUM"; continue
    fi

    #
    #  3) 板が**実際に何を実行したか**を確かめる（2 段目の関門・AC-2d）
    #     test_start(__FILE__) が "Test program: <path>/<name>.c" を出す
    #     （fmp3_core/syssvc/test_svc.c:77-81）。ビルドログではなく採取ログで見る。
    #
    C=$(sed 's/\x1b\[[0-9;]*m//g' "$L" | tr -d '\0')
    if echo "$C" | /usr/bin/grep -qa "Test program:"; then
        if ! echo "$C" | /usr/bin/grep -qaE "Test program: .*[/ ]$t\.c"; then
            got="$(echo "$C" | /usr/bin/grep -m1 -a 'Test program:' | cut -c1-90)"
            printf '%-16s %-10s %s\n' "$tag" "WRONG_APP" "$got" | tee -a "$SUM"; continue
        fi
    fi

    #  4) 判定（方式(a) 版・上流 run_fmp_test.sh:49-54 と同じ規則・同じ順序）
    if   echo "$C" | /usr/bin/grep -qaE "TTSP_RESULT: FAIL|## Unexpected|## Assertion|## Internal"; then R=FAIL
    elif echo "$C" | /usr/bin/grep -qaE "TTSP_RESULT: PASS|All check points passed";              then R=PASS
    elif echo "$C" | /usr/bin/grep -qa  "TTSP_RESULT: DONE";                                      then R=DONE
    elif echo "$C" | /usr/bin/grep -qa  "This test program is not necessary";                     then R=SKIP
    else R=NO_MARKER; fi
    printf '%-16s %s\n' "$tag" "$R" | tee -a "$SUM"
  done
done

echo "=== summary ==="; cat "$SUM"
P=$(/usr/bin/grep -cE ' PASS$' "$SUM"); D=$(/usr/bin/grep -cE ' DONE$' "$SUM")
S=$(/usr/bin/grep -cE ' SKIP$' "$SUM"); F=$(/usr/bin/grep -cE ' FAIL$' "$SUM")
BO=$(/usr/bin/grep -cE ' BUILD_OK$' "$SUM")
O=$(/usr/bin/grep -cE 'NO_MARKER|BUILD_FAIL|FLASH_FAIL|NO_SOURCE|NO_IMAGE|WRONG_APP' "$SUM")
echo "PASS=$P DONE=$D SKIP=$S FAIL=$F BUILD_OK=$BO OTHER=$O"
#  走った件数と数えた件数がずれていないことを見せる（分類の取りこぼしの検出）
echo "行数=$(wc -l < "$SUM") 内訳合計=$(( P + D + S + F + BO + O ))"

#
#  svn 実績（方式(a)・PRC=2）との突き合わせ。**期待値の表は書き換えない**。
#  食い違いを**見せる**だけ（AC-3c）。
#
LIST="$REPO/scripts/p4_test_list_svn52.txt"
if [ "$#" -eq 0 ] && [ "$REPEAT" -eq 1 ] && [ -f "$LIST" ]; then
    echo "=== svn 実績（方式(a)・PRC=2）との差（左=svn / 右=今回 seam・PRC=$PRC）==="
    n=0
    while read -r name exp; do
        case "$name" in ''|'#'*) continue;; esac
        got=$(awk -v n="$name" '$1==n{print $2}' "$SUM")
        if [ "$got" != "$exp" ]; then echo "  $name: $exp -> ${got:-（未実行）}"; n=$((n+1)); fi
    done < "$LIST"
    echo "食い違い $n 件"
fi
