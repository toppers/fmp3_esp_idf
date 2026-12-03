#!/bin/bash
#
#  M5 表示スモーク QEMU 実行（m5/app/m5_cores3_eval/qemu）。実機不要。
#  SRAM plain ELF を作り QEMU(esp32s3) で走らせ、C++ ランタイム＋.ctors 走査＋
#  表示シーケンス（DisplayModel）＋実 M5GFX 経路の実行を検証する。
#  seam XIP（golden 非改変）とは独立。
#
#  使い方:
#    bash m5/app/m5_cores3_eval/qemu/run.sh          # 通常（positive control）
#    M5_QEMU_NC=1 bash .../run.sh                       # negative control（下記）
#
#  合否は exit code で返す（0=PASS、1=FAIL）。判定規則は一義的：
#      PASS = ログに `M5_QEMU_RESULT: PASS`（main_task が最後まで到達した証拠）があり、
#             かつ `TTSP_RESULT: FAIL` が無い。
#      FAIL = 上記以外**すべて**。特に、
#             ・ログが途中で途切れた（ハング／採取タイムアウト）
#             ・configure／build が失敗した
#             ・ELF が無い、シンボル／終端マーカがリンクされていない
#             は**沈黙**として現れるが、いずれも FAIL になる。
#    旧版はスクリプト末尾の `grep -E "\[PC\]|\[M5\]|TTSP_RESULT"` の rc が
#      そのまま exit code になっていた。[PC]/[M5] は序盤で必ず出るため、
#      TTSP_RESULT に到達しなくても rc=0（＝常時 PASS ハーネス）だった。
#
#  negative control（M5_QEMU_NC）: ハーネスが本当に FAIL を出せることの実演。
#      1 = 終端マーカを出さずに正常終了   2 = 直前で無限ループ（ハング）
#      3 = 意図的な check_assert 失敗
#      4 = S3: begin() 段階トレースの記録機構（m5_bt_enter）を殺す
#          → nenters=0 → check_assert 失敗 → FAIL になるべき
#      5 = S3: --wrap の mangled 名を 1 文字壊す
#          → __real_* が未定義のまま残り **リンクが落ちる** べき（fail-closed の実演）
#    いずれも rc=1 になることを期待する。ビルドディレクトリは NC ごとに分離する。
#
#  S6（2026-07-21）観測系の修復スイッチを QEMU で before/after 比較するための
#    受け口。既定は **両方 OFF**（＝実機 seam ビルドの既定と同じ）。
#      M5_QEMU_DIAG=verbose … -DM5_DIAG_VERBOSE=ON  ([WT]/[HB]/[CON]/[I2C]/[PS]/[SPIN])
#      M5_QEMU_DIAG=stage1  … -DM5_DIAG_STAGE1=ON   ([DIAG-*]/[RECAP]/[PC-*])
#      M5_QEMU_DIAG=all     … 両方
#      M5_QEMU_DIAG=s6a     … -DM5U_S6A_DRAW=ON     (S6-a 描画経路のコンパイル/到達確認)
#    これは「スイッチが本当に効くか」の positive control 用である。
#      OFF で消えることだけを見て「直った」と言うのは、スイッチが黙殺されていても
#      同じ見え方をするので証拠にならない（本日 `-D` 黙殺の罠を実際に踏んでいる）。
set -u
REPO="$(cd "$(dirname "$0")/../../../.." && pwd -P)"
SRCDIR="$REPO/m5/app/m5_cores3_eval/qemu"
M5_QEMU_NC="${M5_QEMU_NC:-0}"
M5_QEMU_DIAG="${M5_QEMU_DIAG:-off}"
if [ "$M5_QEMU_NC" = "0" ]; then
    BUILD="$REPO/build/m5_qemu"
    NCARG=""
else
    BUILD="$REPO/build/m5_qemu_nc$M5_QEMU_NC"
    NCARG="-DM5_QEMU_NC=$M5_QEMU_NC"
fi
DIAGARG=""
case "$M5_QEMU_DIAG" in
    off)      ;;
    verbose)  DIAGARG="-DM5_DIAG_VERBOSE=ON";                        BUILD="${BUILD}_verbose" ;;
    stage1)   DIAGARG="-DM5_DIAG_STAGE1=ON";                         BUILD="${BUILD}_stage1"  ;;
    all)      DIAGARG="-DM5_DIAG_VERBOSE=ON -DM5_DIAG_STAGE1=ON";     BUILD="${BUILD}_all"     ;;
    s6a)      DIAGARG="-DM5U_S6A_DRAW=ON";                            BUILD="${BUILD}_s6a"     ;;
    #  S6-b：タッチ実操作。QEMU にタッチパネルは無いので**押下ゼロが正常**。
    #    ここで確かめるのは「経路が実際に走ること（到達可能性）」であって
    #    「タッチが取れること」ではない。合否は M5_QEMU_RESULT: PASS のみで決める。
    s6b)      DIAGARG="-DM5U_S6B_TOUCH=ON -DM5U_S6A_DRAW=OFF";        BUILD="${BUILD}_s6b"     ;;
    #  S6-b の negative control：合成タッチを注入する。押下カウンタ・verdict 判定・
    #    座標順序判定が**本当に動く**ことを HW 無しで実演する（詳細は S6b-plan §4-1 NC-4）。
    #    期待: touch=FAIL_NC_DIRTY（触らない窓でも押下が出る）／xyorder=PASS。
    s6b-fake) DIAGARG="-DM5U_S6B_TOUCH=ON -DM5U_S6A_DRAW=OFF -DM5U_S6B_NC_FAKE=ON"
              BUILD="${BUILD}_s6bfake" ;;
    *) echo "M5_QEMU_DIAG は off|verbose|stage1|all|s6a|s6b|s6b-fake のいずれか（実測 '$M5_QEMU_DIAG'）" >&2; exit 1 ;;
esac
#  QEMU 短縮後（M5_QEMU_HARNESS）の実測所要は ~35s。余裕を見て 90s。
CAPTURE_SEC="${CAPTURE_SEC:-90}"

fail() { echo "==== 判定 ===="; echo "M5_QEMU_VERDICT: FAIL ($*)"; exit 1; }

TC="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_*/xtensa-esp-elf/bin 2>/dev/null | sort | tail -1)"
[ -n "$TC" ] || fail "toolchain not found"
export PATH="$TC:$PATH"
: "${SOURCE_DATE_EPOCH:=1500000000}"; export SOURCE_DATE_EPOCH

echo "==== configure + build (SRAM plain ELF)${NCARG:+  [$NCARG]} ===="
rm -rf "$BUILD"
# shellcheck disable=SC2086
cmake -S "$SRCDIR" -B "$BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-xtensa-esp32s3.cmake" \
    $NCARG $DIAGARG \
    > "$BUILD.cfg.log" 2>&1 || { tail -30 "$BUILD.cfg.log"; fail "configure"; }
cmake --build "$BUILD" > "$BUILD.bld.log" 2>&1 || { tail -40 "$BUILD.bld.log"; fail "build"; }
[ -x "$BUILD/fmp" ] || fail "no ELF"
echo "BUILD: OK  ($BUILD/fmp)"

#  NC が本当にビルドへ効いたことを確かめる（CMake のキャッシュ変数は自動では
#    コンパイル定義にならない。これを取り違えると NC が全部 PASS してしまう）。
if [ "$M5_QEMU_NC" != "0" ]; then
    /usr/bin/grep -q "negative control M5_QEMU_NC=$M5_QEMU_NC 有効" "$BUILD.cfg.log" \
        || fail "NC=$M5_QEMU_NC がビルドへ伝播していない（CMakeLists の伝播漏れ）"
    echo "NC CHECK: OK  (M5_QEMU_NC=$M5_QEMU_NC がコンパイル定義として伝播)"
fi

#  同上：診断スイッチが本当にコンパイル定義になったか（`-D` 黙殺の罠の検出）。
#    CMakeLists.txt が実際に付いた定義を message(STATUS) で吐くので、それを照合する。
case "$M5_QEMU_DIAG" in
    verbose) _want="[M5_DIAG_VERBOSE]" ;;
    stage1)  _want="[M5_DIAG_STAGE1]" ;;
    all)     _want="[M5_DIAG_VERBOSE;M5_DIAG_STAGE1]" ;;
    *)       _want="" ;;
esac
if [ -n "$_want" ]; then
    /usr/bin/grep -qF "M5 QEMU harness: diag defs = $_want" "$BUILD.cfg.log" \
        || fail "M5_QEMU_DIAG=$M5_QEMU_DIAG がコンパイル定義へ伝播していない（期待 '$_want'）"
    echo "DIAG CHECK: OK  (diag defs = $_want)"
fi
if [ "$M5_QEMU_DIAG" = "s6a" ]; then
    /usr/bin/grep -qF "M5 QEMU harness: s6a draw = [M5U_S6A_DRAW]" "$BUILD.cfg.log" \
        || fail "M5U_S6A_DRAW がコンパイル定義へ伝播していない"
    #  到達不能で最適化により消える（無効 NC 型 (b)）を排除するため、
    #    シンボルとマーカ文字列の**両方**を ELF で確かめる。
    "${TC}/xtensa-esp-elf-nm" "$BUILD/fmp" | /usr/bin/grep -qE " T m5_unified_draw_s6a\$" \
        || fail "m5_unified_draw_s6a が T としてリンクされていない"
    #  strings(1) は非 ASCII を区切りにするので日本語マーカを誤判定する。grep -aF を使う。
    /usr/bin/grep -aqF "[S6A] beat=" "$BUILD/fmp" \
        || fail "S6A マーカ文字列が ELF に無い"
    echo "S6A CHECK: OK  (M5U_S6A_DRAW 伝播 ＋ T m5_unified_draw_s6a ＋ マーカ文字列)"
fi
if [ "$M5_QEMU_DIAG" = "s6b" ] || [ "$M5_QEMU_DIAG" = "s6b-fake" ]; then
    if [ "$M5_QEMU_DIAG" = "s6b" ]; then _sw="[M5U_S6B_TOUCH]"
    else _sw="[M5U_S6B_TOUCH;M5U_S6B_NC_FAKE]"; fi
    /usr/bin/grep -qF "M5 QEMU harness: s6a draw = $_sw" "$BUILD.cfg.log" \
        || fail "M5U_S6B_* がコンパイル定義へ伝播していない（-D 黙殺の罠。期待 '$_sw'）"
    "${TC}/xtensa-esp-elf-nm" "$BUILD/fmp" | /usr/bin/grep -qE " T m5_unified_touch_s6b\$" \
        || fail "m5_unified_touch_s6b が T としてリンクされていない"
    #  同時に S6-a 側が**消えている**ことも確かめる（このビルドは S6A_DRAW=OFF）。
    #    これが確かめられないと「両方入っている構成を s6b と呼んでいる」ことに気付けない。
    "${TC}/xtensa-esp-elf-nm" "$BUILD/fmp" | /usr/bin/grep -qE " T m5_unified_draw_s6a\$" \
        && fail "S6A_DRAW=OFF のはずなのに m5_unified_draw_s6a がリンクされている"
    #  strings(1) は非 ASCII を区切りにするので日本語マーカを誤判定する。grep -aF を使う。
    for s in "[S6B]   PRESS xy(x<<16|y)=" \
             "==== [S6B] WINDOW 0 : DO NOT TOUCH (NC-pre) ====" \
             "==== [S6B] WINDOW 4 : DO NOT TOUCH (NC-post) ====" \
             "[S6B] VERDICT touch=PASS_NC_CLEAN_PC_GOT" \
             "[S6B] VERDICT touch=FAIL_PC_NO_TOUCH" ; do
        /usr/bin/grep -aqF "$s" "$BUILD/fmp" || fail "S6B マーカ文字列が ELF に無い: $s"
    done
    #  NC-FAKE マーカの在/不在が -D と一致していること（fail-closed の両側検査）。
    if [ "$M5_QEMU_DIAG" = "s6b-fake" ]; then
        /usr/bin/grep -aqF "[S6B] NC-FAKE-BUILD" "$BUILD/fmp" \
            || fail "NC-FAKE ビルドなのに NC-FAKE マーカが ELF に無い（NC が空振りする）"
    else
        /usr/bin/grep -aqF "[S6B] NC-FAKE-BUILD" "$BUILD/fmp" \
            && fail "通常ビルドなのに NC-FAKE マーカが ELF に在る"
    fi
    echo "S6B CHECK: OK  (M5U_S6B_* 伝播 ＋ T m5_unified_touch_s6b ＋ S6A 不在 ＋ マーカ文字列 ＋ NC-FAKE 在/不在)"
fi

#  リンク実体の確認（1-12 の罠：undefined reference でハーネスが黙って壊れていた）。
#    終端マーカ文字列と主要シンボルが本当に ELF に入っていることを確かめる。
#    NC=1 は終端マーカを出さないビルドなので、文字列検査はスキップする。
if [ "$M5_QEMU_NC" != "1" ]; then
    strings "$BUILD/fmp" | /usr/bin/grep -q "M5_QEMU_RESULT: PASS" \
        || fail "終端マーカ文字列が ELF に無い（m5_qemu_main.c がリンクされていない）"
fi
#  BL-H-4（2026-08-08）：本ハーネスは既定 TNUM_PRCID=1 に変更した。
#  m5_crit_core_viol_test（PRC2 専用の A-1 検出器 positive control）は
#  crit_nest_test.c 側で `#if TNUM_PRCID >= 2` によりこのビルドから消えた
#  ため、必須シンボル一覧から外した（詳細 非公開作業記録/20260808-m5crit-lx6-xcore-safe/
#  README.md §3-2、CMakeLists.txt 冒頭コメント）。
for sym in main_task m5_gfx_run m5_display_smoke_run esp_run_init_array m5_crit_nest_test; do
    "${TC}/xtensa-esp-elf-nm" "$BUILD/fmp" | /usr/bin/grep -qE " [Tt] ${sym}\$" \
        || fail "シンボル未リンク: $sym"
done
echo "LINK CHECK: OK  (終端マーカ文字列＋主要シンボルを ELF 内に確認)"

#  S3：begin() 段階トレース（--wrap）の実在確認。
#    (1) ラッパ関数が本当に T としてリンクされていること
#        → 「出なかった段階」を「呼ばれていない」と読んでよい根拠になる
#          （＝無効 NC 型 (b)「到達不能で最適化により消えた」の排除）。
#    (2) 段階ラベル文字列が ELF 内に実在すること（同上）。
#    NC=1 は終端マーカ省略ビルドだが wrap は残るので分岐しない。
if [ "$M5_QEMU_NC" != "5" ]; then
    M5_WRAPS="_ZN5m5gfx5M5GFX9init_implEbb
_ZN2m59M5Unified16_check_boardtypeEN4lgfx6boards7board_tE
_ZN2m59M5Unified13_setup_pinmapEN4lgfx6boards7board_tE
_ZN2m59M5Unified10_setup_i2cEN4lgfx6boards7board_tE
_ZN2m59M5Unified10_setup_ledEN4lgfx6boards7board_tE
_ZN2m59M5Unified6_beginERKNS0_8config_tE
_ZN2m511Power_Class5beginEv
_ZN2m59M5Unified12_begin_audioERNS0_8config_tE
_ZN2m59M5Unified6updateEv
_ZN2m59M5Unified14_begin_rtc_imuERKNS0_8config_tE
_ZN2m59RTC_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE
_ZN2m59IMU_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE
_ZN4lgfx2v112Touch_FT5x064initEv"
    _nw=0
    for w in $M5_WRAPS; do
        "${TC}/xtensa-esp-elf-nm" "$BUILD/fmp" | /usr/bin/grep -qE " T __wrap_${w}\$" \
            || fail "begin-trace ラッパ未リンク: __wrap_$w"
        "${TC}/xtensa-esp-elf-nm" "$BUILD/fmp" | /usr/bin/grep -qE " T ${w}\$" \
            || fail "begin-trace の実体（__real_ 側）が ELF に無い: $w"
        _nw=$((_nw + 1))
    done
    #  出なかった段階の判定根拠：ラベル文字列が ELF に実在すること。
    for s in "PT Touch_FT5x06::init" "P6a Power_Class::begin" "P9b IMU_Class::begin"; do
        strings "$BUILD/fmp" | /usr/bin/grep -q "$s" \
            || fail "begin-trace ラベル文字列が ELF に無い: $s"
    done
    echo "WRAP CHECK: OK  ($_nw 本の __wrap_/実体 が ELF に実在。ラベル文字列も実在)"
fi

echo "==== QEMU 実行（最大 ${CAPTURE_SEC}s） ===="
"$REPO/scripts/run_qemu.sh" "$BUILD/fmp" "$CAPTURE_SEC" 2>&1 | tee "$BUILD.qemu.txt"

echo "==== 主要チェックポイント（参考出力） ===="
/usr/bin/grep -aE "\[PC\]|\[M5\]|\[CRIT\] ALL PASS|\[LIVE\]|TTSP_RESULT|M5_QEMU_RESULT|\[BEGIN\]|\[M5U\]|\[S6B\]" \
    "$BUILD.qemu.txt" || true

echo "==== 判定 ===="
if /usr/bin/grep -aq "TTSP_RESULT: FAIL" "$BUILD.qemu.txt"; then
    fail "TTSP_RESULT: FAIL（check_assert/check_ercd が失敗）"
fi
if ! /usr/bin/grep -aq "M5_QEMU_RESULT: PASS" "$BUILD.qemu.txt"; then
    fail "終端マーカ M5_QEMU_RESULT: PASS が出力されなかった（ハング／途中終了／採取タイムアウト）"
fi
echo "M5_QEMU_VERDICT: PASS"
exit 0
