#!/bin/bash
#
#  #45 D-3 の LX6 実機ランナー（`scripts/run_tests_seam_realhw_cmake_lx6.sh`）の
#  **negative control 3 本 ＋ DRYRUN ＋ ビルド 1 本**を**再実演**する台本。
#
#  なぜ台本にするか（レビュー B-8・教訓 16）: 前回は同じ検査を**手打ち**でやって
#  結果を散文で書いた。**再実演できない証跡は証跡ではない。**
#  ⇒ 出力を `*-matrix.txt` 粒度（1 行 1 事実）で出し、コミットする。
#
#  判定は「rc != 0」ではなく **その検査に固有のメッセージが出たこと**で見る。
#   最初の版は `OUTDIR` を渡し忘れ、3 本とも「OUTDIR 未設定」で落ちていた。
#   NC1 は usage 文字列に `DUT_MAC=…` が含まれるため **grep 'DUT_MAC' が誤って一致し
#   「FIRED」と表示した**——**別の理由で落ちたのを NC 成立と誤読する形**だった。
#   ⇒ 固有語（`既定は持たない` / `allowlist に無い` / `番号は個体を同定できない`）で照合する。
#
#  **実機には触らない**: NC は引数検査で落ちるところまで、DRYRUN は
#  ランナー自身が `read_mac` の手前で終わる（`:78-80`）。書込みも採取もしない。
#
#  使い方:
#      bash scripts/nc_run_tests_lx6_runner.sh                 # 既定（DRYRUN のポートは自動選択）
#      DRY_PORT=/dev/serial/by-id/…-if00 DRY_MAC=aa:.. bash …  # 明示
#      OUT=path.txt bash …
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../esp/boot/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"; cd "$REPO" || exit 1
R=scripts/run_tests_seam_realhw_cmake_lx6.sh
OUT="${OUT:-$REPO/build/nc-lx6-runner-matrix.txt}"
LOGD="${LOGD:-$REPO/build/nc-lx6-runner}"
mkdir -p "$LOGD"

#  DRYRUN 用: allowlist に在る MAC と、**実在する** by-id を 1 組。
#   DRYRUN はボードに触らないので、MAC と板の対応が合っていなくても構わない
#   （合っているかを確かめるのは `read_mac` の仕事＝本走側）。
DRY_MAC="${DRY_MAC:-$(dut_mac ca44)}"
if [ -z "${DRY_PORT:-}" ]; then
    DRY_PORT="$(ls /dev/serial/by-id/usb-1a86_USB_Single_Serial_* 2>/dev/null | head -1)"
fi

: > "$OUT"
rec() { printf '%-28s %-6s %s\n' "$1" "$2" "$3" | tee -a "$OUT"; }

echo "# #45 LX6 実機ランナーの NC/DRYRUN/ビルド 再実演（$(date -u +%Y-%m-%dT%H:%MZ) UTC）" >> "$OUT"
echo "# 台本 scripts/nc_run_tests_lx6_runner.sh / 対象 $R" >> "$OUT"
echo "# 実機には触っていない（NC は引数検査・DRYRUN は read_mac の手前で終了）" >> "$OUT"

# ---------------------------------------------------------------- NC 1: DUT_MAC 無し
o="$LOGD/nc1.log"
( unset DUT_MAC; PORT="$DRY_PORT" OUTDIR="$LOGD/nc1out" DRYRUN=1 bash "$R" ) > "$o" 2>&1; rc=$?
if [ "$rc" -ne 0 ] && /usr/bin/grep -qa '既定は持たない' "$o"; then
    rec NC1-no-DUT_MAC FIRED "rc=$rc / $(head -1 "$o" | cut -c1-90)"
else
    rec NC1-no-DUT_MAC NOT_FIRED "rc=$rc これは検査が効いていない"
fi

# ---------------------------------------------------------------- NC 2: allowlist 外の MAC
o="$LOGD/nc2.log"
DUT_MAC="de:ad:be:ef:00:01" PORT="$DRY_PORT" OUTDIR="$LOGD/nc2out" DRYRUN=1 bash "$R" > "$o" 2>&1; rc=$?
if [ "$rc" -ne 0 ] && /usr/bin/grep -qa 'allowlist に無い' "$o"; then
    rec NC2-mac-not-in-allowlist FIRED "rc=$rc / $(head -1 "$o" | cut -c1-90)"
else
    rec NC2-mac-not-in-allowlist NOT_FIRED "rc=$rc これは検査が効いていない"
fi

# ---------------------------------------------------------------- NC 3: by-id でないポート
o="$LOGD/nc3.log"
DUT_MAC="$DRY_MAC" PORT="/dev/ttyACM0" OUTDIR="$LOGD/nc3out" DRYRUN=1 bash "$R" > "$o" 2>&1; rc=$?
if [ "$rc" -ne 0 ] && /usr/bin/grep -qa '番号は個体を同定できない' "$o"; then
    rec NC3-port-not-by-id FIRED "rc=$rc / $(head -1 "$o" | cut -c1-90)"
else
    rec NC3-port-not-by-id NOT_FIRED "rc=$rc これは検査が効いていない"
fi

# ---------------------------------------------------------------- PC: DRYRUN が通る
#  NC だけでは「常に落ちる」と区別できない ⇒ 通る側も撃つ。
o="$LOGD/dryrun.log"
if [ -z "$DRY_PORT" ] || [ ! -e "$DRY_PORT" ]; then
    rec PC-DRYRUN SKIP "LX6 の by-id が無いので撃てない（port=${DRY_PORT:-なし}）"
else
    DUT_MAC="$DRY_MAC" PORT="$DRY_PORT" OUTDIR="$LOGD/dryout" DRYRUN=1 bash "$R" > "$o" 2>&1; rc=$?
    if [ "$rc" -eq 0 ] && /usr/bin/grep -qa 'ボードには触れていない' "$o"; then
        rec PC-DRYRUN PASS "rc=0 / $(tail -1 "$o" | cut -c1-90)"
    else
        rec PC-DRYRUN FAIL "rc=$rc（$o を見ること）"
    fi
fi

# ---------------------------------------------------------------- PC: LX6 seam で 1 件建つ
#  ランナーと同じ configure/build 行（`$R:124-131`）を使う。
B="$LOGD/build-test_sem1"
o="$LOGD/build-test_sem1.log"
XBIN="$(ls -d "$HOME"/.espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin 2>/dev/null | head -1)"
if [ -z "$XBIN" ]; then
    rec PC-build-test_sem1 SKIP "xtensa-esp-elf(esp-14) が無い"
else
    rm -rf "$B"
    (
      export PATH="$XBIN:$PATH" SOURCE_DATE_EPOCH=1500000000 LC_ALL=en_US.UTF-8
      cmake -S "$REPO" -B "$B" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-xtensa-esp32.cmake" \
        -DA1_CHIP=esp32 -DA1_VARIANT=smp \
        -DA1_APP=test_sem1 -DA1_APP_CFG=test_sem1 -DA1_PRC_NUM=2 \
      && cmake --build "$B"
    ) > "$o" 2>&1; rc=$?
    bin="$B/xip/app_xip.bin"
    if [ "$rc" -eq 0 ] && [ -s "$bin" ]; then
        rec PC-build-test_sem1 PASS "sha256=$(sha256sum "$bin" | cut -c1-16)… size=$(stat -c%s "$bin")"
    else
        rec PC-build-test_sem1 FAIL "rc=$rc（$o の末尾を見ること）"
    fi
fi

echo
echo "==== まとめ（$OUT）===="
cat "$OUT"
