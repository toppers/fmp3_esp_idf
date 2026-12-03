#!/bin/bash
#
#  方式(a)用 libfmp3.a のビルド（**本 repo 版・CMake 駆動**）
#  =========================================================
#  ESP32-P4 統合 段2（2026-08-14）。
#  計画: 非公開作業記録/20260814-p4-integration-plan/PLAN.md §3 段2
#  判定: 非公開作業記録/20260814-p4-stage2/AC.md
#  記録: 非公開作業記録/20260814-p4-stage2/README.md
#
#  【このファイルだけが svn からの取り込みではなく本 repo の新規である】
#  同じディレクトリの CMakeLists.txt / sdkconfig.defaults / main/CMakeLists.txt /
#  main/fmp_loader.c は svn `target/m5stamp_esp32p4_gcc/tools/fmp_loader/` からの
#  **バイト同一の取り込み**である（出典と sha256 は ../IMPORT_PROVENANCE.md、
#  検査は cmake/a1_p4_tools_import_audit.sh）。
#
#  なぜ「同じ名前・同じ出力先」で置き換えるのか:
#    main/CMakeLists.txt:41-50 が
#      add_custom_command(OUTPUT ${FMP3_DIR}/fmp3_build/libfmp3.a
#                         COMMAND ${FMP3_DIR}/build_fmp3_lib.sh ...)
#    と書いている。ここに手を入れずに済ませれば、IDF 側 4 ファイルは svn と
#    **バイト同一**のまま使える。すると
#      「最終イメージの差は libfmp3.a の差だけ」
#    が構造的に成立し、svn ビルドと本 repo ビルドの A/B が意味を持つ（AC-1）。
#
#  上流（svn）との違い:
#    上流   : ruby configure.rb + make（classic）で objs/*.o を作り objcopy → ar
#    本 repo: CMake（本 repo の正準ビルド。classic は 2026-07-20 に全廃）で
#             *.obj を作り、cmake/a1_p4_make_libfmp3.sh が同じ objcopy → ar を行う
#    改名の内容（.text→.iram1.fmptext、.kernel_data_CLS_*/.stack_CLS_*→.data.fmp*）と
#    cfg1_out 系の除外は**同じ**である。根拠は a1_p4_make_libfmp3.sh の冒頭コメント。
#
#  環境変数（svn run_fmp_test.sh / build_fmp3_lib.sh と同じ綴りで受ける）:
#    FMP_APPNAME   アプリ名（既定 fmp_app）
#    FMP_APP       アプリの置き場所。svn は絶対パスだったが、本版は
#                  "tools"（既定・target/.../tools/<name>/）か
#                  "test"（fmp3_core/test/<name>.c）の 2 択の**種別**で受ける
#    PRC_NUM       プロセッサ数（既定 2）
#    EXTRA_SOBJS   svn 互換。"test_svc.o" を含むなら test_svc.c をリンクする
#                  （FMP_APP=test のときは既定で入るので通常は指定不要）
#    NO_COPROC     1 なら HWLP/PIE を無効化（上流 Makefile.chip:67 と同じ意味）
#    FMP_CFG       svn 互換。test_cpuexc[N] の共通 cfg は CMake 側が自動で解決するので
#                  **本版では指定不要**。指定された場合は「効かない」ことを明示して止める
#    BUILDDIR      build ディレクトリ（既定 <repo>/build/p4-method-a）
#
#  **黙って無視しない**: 本版が解釈できない上流環境変数（EXTRA_COPTS 等）が
#  設定されていたら、握り潰さずに非 0 で止める（指定したのに効かない、を作らない）。
#
set -u

HERE="$(cd "$(dirname "$0")" && pwd -P)"
#  <repo>/fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_loader/ から repo root を導く
REPO="$(cd "$HERE/../../../../.." && pwd -P)"
[ -f "$REPO/CMakeLists.txt" ] && [ -d "$REPO/fmp3/fmp3_core" ] || {
    echo "[p4-lib] repo root を特定できない: $REPO" >&2; exit 2; }

die() { echo "[p4-lib] 中止: $*" >&2; exit 1; }

APPNAME="${FMP_APPNAME:-fmp_app}"
APPKIND="${FMP_APP:-tools}"
PRC="${PRC_NUM:-2}"
BUILD="${BUILDDIR:-$REPO/build/p4-method-a}"
OUTLIB="$HERE/fmp3_build/libfmp3.a"

case "$APPKIND" in
    tools|test|eth) ;;
    *) die "FMP_APP は tools / test / eth（指定=$APPKIND）。svn 版と違い絶対パスは受けない" ;;
esac

#  解釈できない上流の口は握り潰さずに止める
for v in EXTRA_COPTS EXTRA_LDFLAGS FMP_EXTRA_APPDIRS FMP_EXTRA_OBJS PIE_LAZY; do
    if [ -n "${!v:-}" ]; then
        die "$v は本版（CMake 駆動）では未対応。指定されたのに効かない状態を作らないために止める"
    fi
done
if [ -n "${FMP_CFG:-}" ]; then
    die "FMP_CFG は本版では不要（test_cpuexc[N] の共通 cfg は CMake 側が解決する）。
  指定されたのに効かない状態を作らないために止める"
fi

#  段E（2026-08-15）: ボード選択。既定は m5stamp_esp32p4＝従来の呼び出しは不変。
#  未知の名前は CMake 側（a1_p4_stage1.cmake）が fail-closed で落とす。
BOARD="${FMP_BOARD:-m5stamp_esp32p4}"

CM_ARGS=(-DA1_CHIP=esp32p4 -DA1_P4_METHOD_A=ON
         -DA1_P4_APP="$APPNAME" -DA1_P4_APPDIR="$APPKIND"
         -DA1_P4_BOARD="$BOARD"
         -DA1_P4_PRC_NUM="$PRC")
if [ -n "${NO_COPROC:-}" ]; then CM_ARGS+=(-DFMP3_P4_NO_COPROC=ON); fi
#  段E（2026-08-15）: Ethernet のグルーを FMP3 側へ配線する（FMP_APP=eth のとき自動）
if [ "$APPKIND" = "eth" ]; then
    CM_ARGS+=(-DA1_P4_ETH=ON)
    #  eth アプリのビルド時定数（未設定なら CMake 側で何も定義しない＝アプリの既定が効く）
    for v in NET_SERVER_IP NET_SERVER_UDP_PORT NET_SERVER_TCP_PORT NET_HTTP_PORT NET_HTTP_PATH NET_PING_EXTRA_IP; do
        val="${!v:-}"
        [ -n "$val" ] && CM_ARGS+=(-DA1_P4_$v="$val")
    done
fi

#  EXTRA_SOBJS は svn 互換のためだけに見る。histogram.o（perf 系）は段2 の
#  対象外（52 件に perf は無い）なので、要求されたら黙って落とさず止める。
case "${EXTRA_SOBJS:-}" in
    *histogram.o*) die "EXTRA_SOBJS に histogram.o が入っている（perf 系）。段2 の射程外" ;;
esac

#
#  ツールチェーンは **この台本の中で固定する**（呼び出し側の PATH に依存しない）。
#
#  【なぜ内側で切り替えるのか（2026-08-14 実測）】
#  本台本は `idf.py build` からも呼ばれる（main/CMakeLists.txt:41-46 の
#  add_custom_command）。ところが ESP-IDF v5.5.4 は
#  `tools/cmake/tool_version_check.cmake:36` で **riscv32-esp-elf の版を
#  esp-14.2.0_20260121 に限定**しており、呼び出し側の PATH に
#  esp-14.2.0_20241119 を差し込むと **IDF 側のビルドが落ちる**（実測）。
#  一方 FMP3 側は段1 と svn 参照ビルドが esp-14.2.0_20241119 で採られており、
#  等価比較のためにはそちらへ揃えたい。
#  ⇒ **IDF 側は IDF の版のまま・FMP3 側だけこの台本の中で 20241119 に切替える**。
#     （FMP3 は libfmp3.a として渡すだけなので、GCC 14.2.0 同士で ABI は同じ。）
#
P4_TC="${P4_RISCV_TOOLCHAIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20241119/riscv32-esp-elf/bin}"
[ -x "$P4_TC/riscv32-esp-elf-gcc" ] \
    || die "FMP3 用のツールチェーンが無い: $P4_TC/riscv32-esp-elf-gcc
  P4_RISCV_TOOLCHAIN=<bin dir> で場所を変えられる"
export PATH="$P4_TC:$PATH"

#  クリーンビルド。svn 版も毎回 rm -rf している（run_fmp_test.sh:28 も同様）ので
#  「前のテストの obj が混ざる」事故が起きない側に揃える。
rm -rf "$BUILD"
cmake -S "$REPO" -B "$BUILD" -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-riscv-esp32p4.cmake" \
      "${CM_ARGS[@]}" >"$BUILD.cfg.log" 2>&1
rc=$?
[ $rc -eq 0 ] || { sed 's/^/    /' "$BUILD.cfg.log" >&2; die "cmake configure 失敗 (rc=$rc)"; }

cmake --build "$BUILD" >"$BUILD.build.log" 2>&1
rc=$?
[ $rc -eq 0 ] || { tail -40 "$BUILD.build.log" | sed 's/^/    /' >&2; die "cmake build 失敗 (rc=$rc)"; }

[ -f "$BUILD/libfmp3.a" ] || die "libfmp3.a が出来ていない（POST_BUILD が走っていない）"

mkdir -p "$HERE/fmp3_build" || die "出力先を作れない"
cp -p "$BUILD/libfmp3.a" "$OUTLIB" || die "libfmp3.a を配置できない"

n=$(riscv32-esp-elf-ar t "$OUTLIB" | wc -l)
echo "[p4-lib] built: $OUTLIB ($n objs, app=$APPNAME[$APPKIND], board=$BOARD, PRC_NUM=$PRC)"
