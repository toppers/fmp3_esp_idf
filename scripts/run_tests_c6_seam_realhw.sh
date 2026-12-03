#!/bin/bash
#
#  ESP32-C6（M5NanoC6）実機で FMP3 の test/ と test_ovr/ を **seam** で走らせる runner
#  ==========================================================================
#  ESP32-C6 統合 段3 Task 2（2026-09-14）。判定基準: 非公開作業記録/20260913-c6-stage3/AC.md AC-2
#
#  型: scripts/run_tests_p4_seam_realhw.sh（P4 版）。C6 との違い:
#    - **PRC_NUM は固定 1**（C6 は単一 HP コアのみ。target_kernel.h が
#      TNUM_PRCID!=1 を #error にする）。P4 版の PRC 環境変数、
#      A1_C6_PRC_NUM cmake 引数は存在しない（渡す必要も渡す口も無い）。
#    - 対象の既定は **`bash scripts/test_list.sh`**（fmp3_core/test の全件
#      から test_dlynse を除いたもの ＋ fmp3/test_ovr/ の上書き版）。
#      P4 版は fmp3_core/test/ のみで test_ovr を含まない。
#    - テスト名から APPDIR を決める: `fmp3/test_ovr/<t>.c` が在れば
#      test_ovr、無ければ test（test_ovr にあるものは core 側と重複しない
#      ＝ scripts/test_list.sh の定義どおり）。
#    - 焼き台本は esp/boot/flash_and_capture_c6_usj.sh（SEAM=1 の変数は無い
#      ＝ seam がこの台本の唯一のモード）。
#    - ビルドログの app 行照合は cmake/a1_c6_stage1.cmake の
#      `message(STATUS "a1-c6: target=... PRC_NUM=... app=... seam=...")` が
#      実際に出す書式 `a1-c6: target=... PRC_NUM=... app=<dir>/<name> seam=ON`
#      に合わせる（行番号は挙げない。ドリフトするため）。
#
#  使い方:
#    bash scripts/run_tests_c6_seam_realhw.sh                    # 既定の対象（test_list.sh）
#    bash scripts/run_tests_c6_seam_realhw.sh test_task1 test_sem1
#    BUILD_ONLY=1 bash scripts/run_tests_c6_seam_realhw.sh       # 焼かずに建つかだけ見る
#  環境変数:
#    OUTDIR     ログの出力先（既定 build/c6-seam-realhw）
#    BUILDDIR   ビルドディレクトリ（既定 build/c6-seam-test）
#               **build/c6-seam は使わない**（preset/Task 1-3 の成果物であり
#               台本や実機採取が見る場所なので、runner が上書きしてはならない、AC-2c）
#    CAPT       1 件あたりの採取上限秒（既定 90）
#    REPEAT     各テストの実行回数（既定 1）
#    BUILD_ONLY 1 なら実機に触れない（分類だけ）
#    EXTRA_CMAKE_ARGS  configure へそのまま追加で渡す cmake 引数（既定空）。
#                      型: scripts/run_tests_p4_seam_realhw.sh（P4 版）と同じ。
#                      段4 Task 1（2026-09-14）で追加。例:
#                        EXTRA_CMAKE_ARGS='-DA1_C6_CPU_FREQ_MHZ=160' \
#                          bash scripts/run_tests_c6_seam_realhw.sh test_dlynse
#
#  対象の既定値（**数を本文に書かない**。定義は scripts/test_list.sh）:
#    bash scripts/test_list.sh の出力全件（fmp3_core/test の test_dlynse 除く全件
#    ＋ fmp3/test_ovr/ の上書き版）。テスト名を引数で渡すとその集合を上書きする
#    （test_dlynse を名指しで走らせたいときはこれを使う。APPDIR=test になる）。
#
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"; cd "$REPO" || exit 1

OUTDIR="${OUTDIR:-$REPO/build/c6-seam-realhw}"
BUILDDIR="${BUILDDIR:-$REPO/build/c6-seam-test}"
CAPT="${CAPT:-90}"
REPEAT="${REPEAT:-1}"
BUILD_ONLY="${BUILD_ONLY:-0}"
EXTRA_CMAKE_ARGS="${EXTRA_CMAKE_ARGS:-}"

#  採取ログの伏字化（fail-closed。他の採取台本と同じ作法。段2 の教訓：
#  相対パスの source は cwd 次第で解決先が変わりうるので $REPO からの絶対パスで読む）。
. "$REPO/esp/boot/redact_on_exit.sh" || exit 1
trap 'redact_on_exit' EXIT

say() { echo "[C6] $*"; }
die() { echo "中止: $*" >&2; exit 1; }

#  preset/Task 1-3 の成果物を壊さない（AC-2c）
case "$BUILDDIR" in
    */build/c6-seam|*/build/c6-seam/) die "BUILDDIR に preset/Task 前段の成果物ディレクトリは使えない: $BUILDDIR" ;;
esac

TOOLCHAIN="$REPO/cmake/toolchain-riscv-esp32c6.cmake"
[ -f "$TOOLCHAIN" ] || die "toolchain が無い: $TOOLCHAIN"

#  段2/Task 1 と同じ環境に揃える
RISCV_BIN="${RISCV_BIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin}"
[ -d "$RISCV_BIN" ] || die "riscv ツールチェーンが無い: $RISCV_BIN"
export PATH="$RISCV_BIN:$PATH"
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1500000000}"
export LC_ALL="${LC_ALL:-en_US.UTF-8}"

#  対象の決定
if [ "$#" -gt 0 ]; then
    TESTS="$*"
else
    TESTS="$(bash "$REPO/scripts/test_list.sh")" || die "test_list.sh が失敗した"
fi
NT=$(echo "$TESTS" | wc -w)
[ "$NT" -gt 0 ] || die "対象が 0 件"

mkdir -p "$OUTDIR" || die "出力先を作れない: $OUTDIR"
SUM="$OUTDIR/summary.txt"; : > "$SUM"

say "対象 $NT 件 / seam / PRC_NUM=1（固定） / 採取上限 ${CAPT}s / 繰り返し $REPEAT / BUILD_ONLY=$BUILD_ONLY / EXTRA_CMAKE_ARGS=$EXTRA_CMAKE_ARGS"
say "ログ: $OUTDIR   ビルド: $BUILDDIR"

for t in $TESTS; do
  #  APPDIR の決定: fmp3/test_ovr/<t>.c が在ればそちら、無ければ core 側の test。
  if [ -f "$REPO/fmp3/test_ovr/$t.c" ]; then
      APPDIR=test_ovr
      SRC="$REPO/fmp3/test_ovr/$t.c"
  else
      APPDIR=test
      SRC="$REPO/fmp3/fmp3_core/test/$t.c"
  fi
  [ -f "$SRC" ] || { printf '%-16s %s\n' "$t" "NO_SOURCE" | tee -a "$SUM"; continue; }

  for ((k=1; k<=REPEAT; k++)); do
    tag="$t"; [ "$REPEAT" -gt 1 ] && tag="$t#$k"
    L="$OUTDIR/$t.$k.log"
    B="$OUTDIR/$t.$k.build.log"

    #
    #  1) ビルド
    #
    #  **毎回まっさらから建てる**。理由は P4 版と同型: アプリを差し替えたのに
    #  前の成果物がそのまま焼かれると、判定は「NO_MARKER が並ぶ」という
    #  もっともらしい嘘になる。seam では app_xip.bin という 1 ファイルが
    #  焼かれる対象なので、stale が残ると気付きにくい。消してから建てる。
    #
    rm -rf "$BUILDDIR"
    {
      cmake -S "$REPO" -B "$BUILDDIR" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
            -DA1_CHIP=esp32c6 -DA1_C6_SEAM=ON \
            -DA1_C6_APP="$t" -DA1_C6_APPDIR="$APPDIR" \
            $EXTRA_CMAKE_ARGS \
        && cmake --build "$BUILDDIR"
    } >"$B" 2>&1
    if [ $? -ne 0 ]; then
        #  なぜ建たなかったかを 1 行だけ添える（後から分類できるように）
        #  $REPO を剥がしてから切る（絶対パスの繰り返しで意味のある文字数が
        #  減るのを防ぐ。P4 版には無かった改善、fix round 1）。
        why="$(/usr/bin/grep -m1 -E "CLS_PRC[0-9]|E_RSATR|undeclared|error:|CMake Error" "$B" | sed "s|$REPO/||g" | cut -c1-110)"
        printf '%-16s %-10s %s\n' "$tag" "BUILD_FAIL" "$why" | tee -a "$SUM"
        continue
    fi
    APP="$BUILDDIR/xip/app_xip.bin"
    [ -f "$APP" ] || { printf '%-16s %s\n' "$tag" "NO_IMAGE" | tee -a "$SUM"; continue; }

    #  頼んだアプリが入っているかを **configure の出力**で確かめる（1 段目の関門）
    if ! /usr/bin/grep -qE "a1-c6: .* app=.*/$t seam=ON" "$B"; then
        printf '%-16s %s\n' "$tag" "WRONG_APP_BUILD" | tee -a "$SUM"; continue
    fi

    if [ "$BUILD_ONLY" = "1" ]; then
        printf '%-16s %s\n' "$tag" "BUILD_OK" | tee -a "$SUM"; continue
    fi

    #
    #  2) 書込み＋採取（MAC 照合は台本の中で fail-closed。SEAM= 変数は無い
    #     （flash_and_capture_c6_usj.sh は seam しかモードを持たない）
    #
    SEAM_APP="$APP" OUT="$L" CAPTURE_SEC="$CAPT" \
        bash "$REPO/esp/boot/flash_and_capture_c6_usj.sh" >"$OUTDIR/$t.$k.flash.log" 2>&1
    if [ $? -ne 0 ]; then
        printf '%-16s %s\n' "$tag" "FLASH_FAIL" | tee -a "$SUM"; continue
    fi

    #
    #  3) 板が**実際に何を実行したか**を確かめる（2 段目の関門、AC-2d）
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

    #  4) 判定（P4 版と同じ規則、同じ順序、上流 run_fmp_test.sh:49-54 相当）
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
#  fix wave 1 (B): CI/呼び出し側が rc だけで成否を判定できるようにする
#  （Codex #1 / Fable Low-4）。FAIL、または OTHER に含まれる分類
#  （NO_MARKER/BUILD_FAIL/FLASH_FAIL/NO_SOURCE/NO_IMAGE/WRONG_APP）が
#  1件でもあれば非0。**scripts/test_list.sh の全61件を対象に流すと、
#  現状 16件の構造的 BUILD_FAIL（test_ovr の一部が持つ意図的な非対応
#  構成）と dcre1/dcre2（動的生成、C6 未対応）が混ざるため、フル実行は
#  設計上 rc=1 になる** -- これは回帰ではない。個々のテストの成否は
#  この rc ではなく summary.txt の行（$SUM）で判定すること。
if [ "$F" -gt 0 ] || [ "$O" -gt 0 ]; then
    exit 1
fi
exit 0
