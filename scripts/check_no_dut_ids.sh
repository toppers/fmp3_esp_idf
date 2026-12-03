#!/bin/bash
#
#  公開物に個体識別子・個人環境の痕跡が無いことを確かめる
#  ==========================================================
#  2026-11-19。公開版に実機の MAC（USB-JTAG の by-id シリアル）・USB ハブの
#  シリアル・ホームディレクトリの絶対パス・個人メモへの参照が 50 ファイル以上
#  残っていたことを受けて新設。scripts/publish.sh が組み立てたツリーに対して呼ぶ。
#
#  使い方:
#    check_no_dut_ids.sh             # cwd の git リポジトリの ls-files を検査する
#    check_no_dut_ids.sh --selftest  # 検査が実際に検査していることの実演
#
#  針:
#    - 実機の MAC 台帳 esp/boot/dut_macs.local（FMP3_DUT_MACS で差し替え可）の
#      全 MAC（小文字・大文字、区切り `:` と `_` の両方）と、KEY=VALUE 行の値。
#    - $HOME の絶対パス（例 /home/<user>/）。
#    - 個人メモの名前（2 件。綴りをそのまま書くと本ファイル自身に当たるので、
#      下の python では分割して組み立てる）。
#  台帳が無ければ **検査できないので非 0**（fail-closed。「針が無いから 0 件」を
#  合格にしない）。値は出力しない——ヒットしたファイル名と針の種類だけを出す。
#
#  終了コード: 0=残存なし / 1=残存あり / 2=検査できない
set -u
HERE="$(cd "$(dirname "$0")" && pwd -P)"
REPO="$(cd "$HERE/.." && pwd -P)"
REG="${FMP3_DUT_MACS:-$REPO/esp/boot/dut_macs.local}"

scan() {  # scan <registry>   cwd の ls-files を検査する
    local reg="$1"
    [ -r "$reg" ] || { echo "check_no_dut_ids: 台帳が無い（検査できない）: $reg" >&2; return 2; }
    git rev-parse --is-inside-work-tree >/dev/null 2>&1 \
        || { echo "check_no_dut_ids: cwd が git リポジトリでない" >&2; return 2; }
    python3 -I - "$reg" "$HOME" <<'EOF'
import re, subprocess, sys
reg, home = sys.argv[1], sys.argv[2]
text = open(reg, encoding="utf-8").read()
needles = {}   # 針 → 種類
macs = set()
for line in text.splitlines():
    body = line.split("#", 1)[0]
    for m in re.findall(r"(?<![0-9A-Fa-f:])(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:])", body):
        macs.add(m.lower())
    kv = re.match(r"\s*[A-Za-z_][A-Za-z0-9_]*=([^\s#]+)", body)
    if kv and len(kv.group(1)) >= 8:
        needles[kv.group(1).lower()] = "台帳の値(KEY=VALUE)"
if not macs:
    print("check_no_dut_ids: 台帳に MAC が 1 個も無い（壊れている）", file=sys.stderr)
    sys.exit(2)
for m in macs:
    needles[m] = "実機 MAC"
    needles[m.replace(":", "_")] = "実機 MAC"
if home.rstrip("/") not in ("", "/"):
    needles[home.rstrip("/").lower() + "/"] = "ホームの絶対パス"
needles["agents_" + "playbook"] = "個人メモへの参照"
needles["usb_" + "devices.md"] = "個人メモへの参照"
files = subprocess.run(["git", "ls-files", "-z"], capture_output=True, check=True).stdout.decode().split("\0")
hits = 0
for f in files:
    if not f:
        continue
    try:
        t = open(f, "rb").read().decode("utf-8", "ignore").lower()
    except (IsADirectoryError, FileNotFoundError):
        continue          # submodule の gitlink など
    kinds = sorted({k for n, k in needles.items() if n in t})
    if kinds:
        hits += 1
        print(f"  残存: {f}  （{', '.join(kinds)}）", file=sys.stderr)
print(f"check_no_dut_ids: 針 {len(needles)} 本（MAC {len(macs)} 個）/ 検査 {len([f for f in files if f])} ファイル / 残存 {hits} ファイル")
sys.exit(1 if hits else 0)
EOF
}

if [ "${1:-}" = "--selftest" ]; then
    T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
    printf '02:00:00:00:ab:cd  # 架空\nHUB_X=0123456789ABCDEF\n' > "$T/reg"
    git -C "$T" init -q r && cd "$T/r" || exit 2
    echo "clean" > a.txt; git add a.txt
    ok=1
    scan "$T/reg" >/dev/null 2>&1;            [ $? -eq 0 ] || { echo "FAIL: 清浄なツリーで非 0"; ok=0; }
    echo "x 02:00:00:00:AB:CD y" > b.txt; git add b.txt
    scan "$T/reg" >/dev/null 2>&1;            [ $? -eq 1 ] || { echo "FAIL: 大文字 MAC を見逃す"; ok=0; }
    echo "dev_02_00_00_00_ab_cd" > b.txt; git add b.txt
    scan "$T/reg" >/dev/null 2>&1;            [ $? -eq 1 ] || { echo "FAIL: _ 区切り MAC を見逃す"; ok=0; }
    echo "hub 0123456789abcdef" > b.txt; git add b.txt
    scan "$T/reg" >/dev/null 2>&1;            [ $? -eq 1 ] || { echo "FAIL: 台帳の値を見逃す"; ok=0; }
    echo "see $HOME/notes" > b.txt; git add b.txt
    scan "$T/reg" >/dev/null 2>&1;            [ $? -eq 1 ] || { echo "FAIL: ホームの絶対パスを見逃す"; ok=0; }
    git rm -q -f b.txt
    scan "$T/nonexistent" >/dev/null 2>&1;    [ $? -eq 2 ] || { echo "FAIL: 台帳が無いのに 2 でない"; ok=0; }
    : > "$T/empty"
    scan "$T/empty" >/dev/null 2>&1;          [ $? -eq 2 ] || { echo "FAIL: MAC 0 個の台帳で 2 でない"; ok=0; }
    [ "$ok" = 1 ] && { echo "check_no_dut_ids selftest PASS（清浄=0 / 大文字・_区切り・台帳値・ホームパス=1 / 台帳なし・空台帳=2）"; exit 0; }
    exit 1
fi

scan "$REG"
