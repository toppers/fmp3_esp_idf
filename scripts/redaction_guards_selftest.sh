#!/usr/bin/env bash
#
# scripts/redaction_guards_selftest.sh
#
# 「秘密の伏字化」まわりのガードが**本当に効いているか**を、
# **偽の資格情報だけ**を使って実演する（実 creds を一切読まない・実機に触らない）。
#
#   A. scripts/check_no_secrets.sh   … pre-commit ガード（綴り違いを止めるか）
#   B. redact_secrets.sh --check-history … 履歴を見る検査（HEAD がきれいでも落ちるか）
#   C. esp/boot/redact_on_exit.sh    … 採取台本の EXIT ガード（fail-open でないか）
#   D. scripts/setup_wifi_ld_links.sh … core.hooksPath の同梱（fresh clone で効くか）
#
# 各項目に **PC（positive control）と NC（negative control）の両方**を置く。
#   PC だけでは「壊れていても同じ顔をする」——差がゼロの結果は、
#   壊れていても正しくても同じに見える。
#
# 使い方: bash scripts/redaction_guards_selftest.sh
#         （引数不要。$TMPDIR に作業ディレクトリを掘り、終了時に消す）

set -u

REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
TD=$(mktemp -d); trap 'rm -rf "$TD"' EXIT
fail=0
pass_n=0
ok()   { echo "  PASS  $*"; pass_n=$((pass_n+1)); }
ng()   { echo "  FAIL $*" >&2; fail=1; }

#  偽の資格情報。実 creds は読まない。
#    （NC の実演で本物の値を使うと、実演のログ自体が漏洩経路になる。）
FAKE_CREDS="$TD/fake_creds.sh"
cat > "$FAKE_CREDS" <<'EOF'
#!/bin/sh
WIFI_STA_SSID=FAKE_SSID_SELFTEST
WIFI_STA_PASS=FakePassw0rdZZZ9
WIFI_STA_BSSID=de:ad:be:ef:00:01
EOF
FAKE_SSID=FAKE_SSID_SELFTEST
FAKE_BSSID_UPPER=DE:AD:BE:EF:00:01          # 大文字綴り（nmcli / OpenOCD が出す形）
FAKE_BSSID_NOSEP=deadbeef0001               # 区切り無し
FAKE_NEARMISS=FAKE_SSID_SELFTESZ            # 1 文字違い（当たってはいけない）

mkrepo() {  # $1=dir  空の git repo を作る
    mkdir -p "$1" && git -C "$1" init -q && git -C "$1" config user.email t@t \
        && git -C "$1" config user.name t
}

echo "=============================================================="
echo "A. check_no_secrets.sh（pre-commit ガード）"
echo "=============================================================="
A="$TD/a"; mkrepo "$A"
mkdir -p "$A/esp/boot"

#  A-PC1: 大文字綴りの BSSID を staged にすると止まるか
printf 'boot log\nBSSID %s seen\n' "$FAKE_BSSID_UPPER" > "$A/log.txt"
git -C "$A" add log.txt
if ( cd "$A" && WIFI_CREDS="$FAKE_CREDS" bash "$REPO/scripts/check_no_secrets.sh" >/dev/null 2>&1 ); then
    ng "A-PC1: 大文字綴りの BSSID を通してしまった（2026-08-05 の欠陥そのもの）"
else
    ok "A-PC1: 大文字綴りの BSSID を止めた"
fi

#  A-NC1【対照】: 修正前の実装（大小区別）なら**素通りする**ことを実演する。
#      これが素通りしなければ A-PC1 の PASS は修正の効果を示していない。
sed 's/| tr .A-Z. .a-z. | "${NORMALISE\[@\]}" \\/|/; s/^\( *\)| grep -a -c -F -- "\$NEEDLE")/\1  grep -a -c -F -- "$VALUE")/' \
    "$REPO/scripts/check_no_secrets.sh" > "$A/old_check.sh"
if bash -n "$A/old_check.sh" 2>/dev/null; then
    if ( cd "$A" && WIFI_CREDS="$FAKE_CREDS" bash "$A/old_check.sh" >/dev/null 2>&1 ); then
        ok "A-NC1【対照】: 修正前の実装は大文字綴りを見逃す（fixture に判別力が在る）"
    else
        ng "A-NC1: 修正前の実装でも止まってしまう ⇒ A-PC1 は修正の効果を示していない"
    fi
else
    ng "A-NC1: 対照用スクリプトを組み立てられなかった（対照が成立していない）"
fi

#  A-PC2: 区切り無し綴りも止まるか
git -C "$A" rm -q --cached log.txt >/dev/null 2>&1
printf 'mac=%s\n' "$FAKE_BSSID_NOSEP" > "$A/log2.txt"; git -C "$A" add log2.txt
if ( cd "$A" && WIFI_CREDS="$FAKE_CREDS" bash "$REPO/scripts/check_no_secrets.sh" >/dev/null 2>&1 ); then
    ng "A-PC2: 区切り無し綴りの BSSID を通してしまった"
else
    ok "A-PC2: 区切り無し綴りの BSSID を止めた"
fi

#  A-NC2: 1 文字違いは止めない（検査器が広すぎないこと）
git -C "$A" rm -q --cached log2.txt >/dev/null 2>&1
printf 'ssid=%s\n' "$FAKE_NEARMISS" > "$A/log3.txt"; git -C "$A" add log3.txt
if ( cd "$A" && WIFI_CREDS="$FAKE_CREDS" bash "$REPO/scripts/check_no_secrets.sh" >/dev/null 2>&1 ); then
    ok "A-NC2: 1 文字違いは通す（誤検出していない）"
else
    ng "A-NC2: 1 文字違いを止めた（検査器が広すぎる）"
fi

#  A-NC3: creds が無ければ**黙って通さない**（fail-closed）
if ( cd "$A" && WIFI_CREDS="$TD/does_not_exist.sh" bash "$REPO/scripts/check_no_secrets.sh" >/dev/null 2>&1 ); then
    ng "A-NC3: creds が無いのに通した（fail-open）"
else
    ok "A-NC3: creds が無いと非 0（fail-closed）"
fi

echo "=============================================================="
echo "B. redact_secrets.sh --check-history（履歴を見る検査）"
echo "=============================================================="
B="$TD/b"; mkrepo "$B"
printf 'connected to %s\n' "$FAKE_SSID" > "$B/leak.txt"
git -C "$B" add leak.txt && git -C "$B" commit -q -m "leak"
git -C "$B" rm -q leak.txt && git -C "$B" commit -q -m "remove from HEAD"
printf 'clean\n' > "$B/ok.txt"; git -C "$B" add ok.txt && git -C "$B" commit -q -m "clean"

#  B-PC1: HEAD はきれい（--check-repo は通る）
if ( cd "$B" && WIFI_CREDS="$FAKE_CREDS" bash "$REPO/scripts/redact_secrets.sh" --check-repo >/dev/null 2>&1 ); then
    ok "B-PC1: --check-repo は通る（HEAD には残っていない）"
else
    ng "B-PC1: fixture の作りが違う（HEAD に残ってしまっている）"
fi
#  B-PC2: ところが履歴には在る ⇒ --check-history は落ちる
#         これが「HEAD がきれい≠公開しても出ない」の実演である
if ( cd "$B" && WIFI_CREDS="$FAKE_CREDS" bash "$REPO/scripts/redact_secrets.sh" --check-history >/dev/null 2>&1 ); then
    ng "B-PC2: 履歴に在るのに --check-history が通った（false negative）"
else
    ok "B-PC2: --check-history が履歴の残存を検出した（--check-repo は通っていた）"
fi
#  B-NC1: 秘密を一度も入れていない repo では通る（always-fail でないこと）
C2="$TD/b2"; mkrepo "$C2"
printf 'nothing here\n' > "$C2/a.txt"; git -C "$C2" add a.txt && git -C "$C2" commit -q -m init
if ( cd "$C2" && WIFI_CREDS="$FAKE_CREDS" bash "$REPO/scripts/redact_secrets.sh" --check-history >/dev/null 2>&1 ); then
    ok "B-NC1【対照】: 秘密の無い repo では通る（always-fail ではない）"
else
    ng "B-NC1: 秘密が無いのに落ちた（always-fail＝検査になっていない）"
fi

echo "=============================================================="
echo "C. redact_on_exit.sh（採取台本の EXIT ガード）"
echo "=============================================================="
#  実台本と同じ配置を作る: <root>/esp/boot/redact_on_exit.sh と <root>/scripts/redact_secrets.sh
mkfake_tree() {  # $1=root
    mkdir -p "$1/esp/boot" "$1/scripts"
    cp "$REPO/esp/boot/redact_on_exit.sh" "$1/esp/boot/"
    cp "$REPO/scripts/redact_secrets.sh"  "$1/scripts/"
}
#  採取台本の骨格（$2 が "early" なら途中で exit する）
mkfake_capture() {  # $1=root $2=mode
    cat > "$1/esp/boot/fake_capture.sh" <<EOF
#!/bin/bash
set -u
OUT="\$1"
. "\$(dirname "\${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT
touch "\$(dirname "\$OUT")/CAPTURE_STARTED"
printf 'boot\nconnected to %s\nBSSID %s\n' "$FAKE_SSID" "$FAKE_BSSID_UPPER" > "\$OUT"
EOF
    [ "$2" = "early" ] && echo 'exit 3' >> "$1/esp/boot/fake_capture.sh"
    [ "$2" = "early" ] || echo 'echo done' >> "$1/esp/boot/fake_capture.sh"
}

#  C-PC1: 正常時は伏字化される
R1="$TD/c1"; mkfake_tree "$R1"; mkfake_capture "$R1" normal
WIFI_CREDS="$FAKE_CREDS" bash "$R1/esp/boot/fake_capture.sh" "$R1/out.log" >/dev/null 2>&1; rc=$?
if [ -f "$R1/out.log" ] && ! grep -qiF -- "$FAKE_SSID" "$R1/out.log" \
   && grep -qF -- '<REDACTED_SSID>' "$R1/out.log" && [ "$rc" -eq 0 ]; then
    ok "C-PC1: 正常時に伏字化された（rc=0・平文なし・置換トークン在り）"
else
    ng "C-PC1: 正常時に伏字化されていない（rc=$rc）"
fi
#  大文字 BSSID も消えていること（0-2 の効果が台本経路でも効くか）
if [ -f "$R1/out.log" ] && ! grep -qiF -- "$FAKE_BSSID_UPPER" "$R1/out.log"; then
    ok "C-PC1b: 大文字綴りの BSSID も伏字化された"
else
    ng "C-PC1b: 大文字綴りの BSSID が残った"
fi

#  C-PC2: **早期 exit 経路**でも伏字化される（かつ終了コードは保たれる）
R2="$TD/c2"; mkfake_tree "$R2"; mkfake_capture "$R2" early
WIFI_CREDS="$FAKE_CREDS" bash "$R2/esp/boot/fake_capture.sh" "$R2/out.log" >/dev/null 2>&1; rc=$?
if [ -f "$R2/out.log" ] && ! grep -qiF -- "$FAKE_SSID" "$R2/out.log" && [ "$rc" -eq 3 ]; then
    ok "C-PC2: 早期 exit でも伏字化された（元の rc=3 を保った）"
else
    ng "C-PC2: 早期 exit 経路で伏字化されていない（rc=$rc）"
fi

#  C-NC1【対照・本題】: 伏字化器を `exit 1` する版に差し替えると、
#                      **平文の採取物が残らない**こと
R3="$TD/c3"; mkfake_tree "$R3"; mkfake_capture "$R3" normal
printf '#!/bin/bash\nexit 1\n' > "$R3/scripts/redact_secrets.sh"
WIFI_CREDS="$FAKE_CREDS" bash "$R3/esp/boot/fake_capture.sh" "$R3/out.log" > "$TD/c3.out" 2> "$TD/c3.err"; rc=$?
plain_left=0
[ -f "$R3/out.log" ] && grep -qiF -- "$FAKE_SSID" "$R3/out.log" && plain_left=1
if [ "$plain_left" -eq 0 ] && [ -f "$R3/out.log.UNREDACTED" ] && [ "$rc" -ne 0 ] \
   && grep -q '伏字化に失敗' "$TD/c3.err"; then
    ok "C-NC1: 伏字化器が壊れると平文を残さず隔離し、警告を出し、rc=$rc（非 0）"
else
    ng "C-NC1: 伏字化器が壊れたのに平文が残った/警告が出ない（rc=$rc, plain_left=$plain_left）"
fi

#  C-NC2【対照】: 伏字化器が**存在しない**と、そもそも採取を始めない
R4="$TD/c4"; mkfake_tree "$R4"; mkfake_capture "$R4" normal
rm -f "$R4/scripts/redact_secrets.sh"
WIFI_CREDS="$FAKE_CREDS" bash "$R4/esp/boot/fake_capture.sh" "$R4/out.log" >/dev/null 2> "$TD/c4.err"; rc=$?
if [ ! -f "$R4/CAPTURE_STARTED" ] && [ ! -f "$R4/out.log" ] && [ "$rc" -ne 0 ]; then
    ok "C-NC2: 伏字化器が無いと採取を始めない（rc=$rc）"
else
    ng "C-NC2: 伏字化器が無いのに採取が始まった（rc=$rc）"
fi

#  C-NC3【対照】: 旧実装（`|| true` 付きトラップ）なら**平文が残る**ことを実演する。
#      これが残らなければ C-NC1 の PASS は修正の効果を示していない。
R5="$TD/c5"; mkfake_tree "$R5"
cat > "$R5/esp/boot/old_capture.sh" <<EOF
#!/bin/bash
set -u
OUT="\$1"
trap '[ -n "\${OUT:-}" ] && [ -f "\${OUT:-}" ] && bash "\$(git rev-parse --show-toplevel 2>/dev/null)/scripts/redact_secrets.sh" --in-place "\$OUT" >/dev/null 2>&1 || true' EXIT
printf 'boot\nconnected to %s\n' "$FAKE_SSID" > "\$OUT"
EOF
#  git repo の外で走らせる＝失敗経路 (i)（rev-parse が失敗してパスが壊れる）
( cd "$TD" && WIFI_CREDS="$FAKE_CREDS" bash "$R5/esp/boot/old_capture.sh" "$R5/out.log" ) >/dev/null 2>&1
if [ -f "$R5/out.log" ] && grep -qF -- "$FAKE_SSID" "$R5/out.log"; then
    ok "C-NC3【対照】: 旧実装は平文を残す（失敗経路 (i) を再現＝fixture に判別力が在る）"
else
    ng "C-NC3: 旧実装でも平文が残らない ⇒ C-NC1 は修正の効果を示していない"
fi

echo "=============================================================="
echo "D. setup_wifi_ld_links.sh（core.hooksPath の同梱）"
echo "=============================================================="
D="$TD/d"; mkrepo "$D"
mkdir -p "$D/scripts" "$D/.githooks"
cp "$REPO/scripts/setup_wifi_ld_links.sh" "$D/scripts/"
cp "$REPO/scripts/check_no_secrets.sh"    "$D/scripts/"
cp "$REPO/.githooks/pre-commit"           "$D/.githooks/"
#  esp-idf submodule は無いので台本は途中で落ちる。
#    それでも hooksPath は設定されていなければならない（fresh clone は必ずこの形）。
( cd "$D" && bash scripts/setup_wifi_ld_links.sh ) >/dev/null 2>&1
got=$(git -C "$D" config --get core.hooksPath || true)
if [ "$got" = ".githooks" ]; then
    ok "D-PC1: 未設定の clone で core.hooksPath=.githooks になった（esp-idf 未取得でも）"
else
    ng "D-PC1: core.hooksPath が設定されなかった（got='$got'）"
fi
#  D-PC2: 冪等（2 回目で壊れない）
( cd "$D" && bash scripts/setup_wifi_ld_links.sh ) >/dev/null 2>&1
got2=$(git -C "$D" config --get core.hooksPath || true)
[ "$got2" = ".githooks" ] && ok "D-PC2: 冪等（2 回目も .githooks）" || ng "D-PC2: 2 回目で壊れた（got='$got2'）"
#  D-NC1: 別の値が入っているときは**黙って上書きしない**
git -C "$D" config core.hooksPath ".other-hooks"
( cd "$D" && bash scripts/setup_wifi_ld_links.sh ) > "$TD/d.out" 2> "$TD/d.err"
got3=$(git -C "$D" config --get core.hooksPath || true)
if [ "$got3" = ".other-hooks" ] && grep -q '警告' "$TD/d.err"; then
    ok "D-NC1: 別の値は上書きせず警告した"
else
    ng "D-NC1: 別の値を黙って上書きした（got='$got3'）"
fi

echo "=============================================================="
if [ "$fail" -eq 0 ]; then
    echo "redaction_guards_selftest: ALL PASS（$pass_n 項目）"
else
    echo "redaction_guards_selftest: FAIL あり" >&2
fi
exit $fail
