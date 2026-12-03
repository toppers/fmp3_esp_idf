#!/bin/bash
#
#  ESP32-P4 段5: target 層直下の「取り込み物」が申告どおりであることの監査
#  ==========================================================================
#  2026-08-15。判定基準: 非公開作業記録/20260815-p4-stage5/AC.md AC-4d/AC-4e
#
#  なぜ要るか:
#    `fmp3/target/m5stamp_esp32p4_gcc/` 直下の 26 本は svn からのバイト同一の
#    取り込みである（段1）。ところが **その事実を検査する仕組みが無かった**
#    ——chip 層には `a1_p4_chip_pristine_audit.sh`、`tools/` には
#    `a1_p4_tools_import_audit.sh` があるのに、ここだけ素通りだった。
#    実際、段E/段T1 で `target_kernel_impl.h` と `target_syssvc.h` が
#    **申告なしに**書き換わっていた（段5 で発見。悪い改変ではないが、
#    「上流と同じものを使っている」という前提が黙って崩れていた）。
#    段5 で `target_test.h` に意図的な乖離を入れるにあたり、
#    **乖離を申告つきで許し、申告外の乖離は止める**仕組みを入れる。
#
#  何と比べるか:
#    svn 作業コピーではなく、**repo に追跡された表**
#    `fmp3/target/m5stamp_esp32p4_gcc/IMPORT_PROVENANCE.md` の sha256 と比べる。
#    svn はこの機械にしか無いので、それを前提にすると他機では
#    「対象なし＝成功」に化ける（always-pass）。tools 版と同じ判断である。
#
#  検査:
#    §1（無改変）    … 表の sha256 と一致すること
#    §2（意図的乖離）… 表の「乖離後 sha256」と一致すること（さらに手を入れたら止まる）
#    §3（本 repo 産）… 存在すること（内容は見ない＝普通に編集してよい）
#    どの節にも載っていないファイルが直下に在れば **未申告追加**として止める。
#    表に在ってファイルが無ければ **欠落**として止める。
#
#  使い方: bash cmake/a1_p4_target_import_audit.sh [<target-dir>]
#  終了コード: 0=申告どおり / 1=乖離・欠落・未申告 / 2=検査できない（表が読めない等）
#
set -u
HERE="$(cd "$(dirname "$0")" && pwd -P)"
REPO="$(cd "$HERE/.." && pwd -P)"
DIR="${1:-$REPO/fmp3/target/m5stamp_esp32p4_gcc}"
DOC="$DIR/IMPORT_PROVENANCE.md"

say() { echo "[p4-target-audit] $*"; }

[ -d "$DIR" ] || { say "対象ディレクトリが無い: $DIR" >&2; exit 2; }
[ -f "$DOC" ] || { say "出典表が無い: $DOC" >&2; exit 2; }

#
#  表の行を **列に分けてから** 判定する。
#  （最初 sed の正規表現 1 本で分類したところ、` *` の後戻りで §1 の行が §3 にも
#    当たった＝分類が二重になった。数え方が信用できなくなるので awk で列に割る。）
#    §1: 2 列で 2 列目が sha256
#    §2: 3 列以上で 2・3 列目が sha256（3 列目＝乖離後）
#    §3: 2 列以上で 2 列目が sha256 でない
#  いずれも 1 列目が `` `name` `` の形であることを要求する。
#
parse() {  # parse <mode>
    awk -v mode="$1" '
        /^\|/ {
            n = split($0, c, "|");
            #  前後の空要素を落として左右を trim
            m = 0; delete f;
            for (i = 2; i < n; i++) { s = c[i]; gsub(/^[ \t]+|[ \t]+$/, "", s); f[++m] = s; }
            if (m < 2) next;
            if (f[1] !~ /^`[^`]+`$/) next;
            name = substr(f[1], 2, length(f[1]) - 2);
            is1 = (f[2] ~ /^`[0-9a-f]{64}`$/);
            is2 = (m >= 3 && f[3] ~ /^`[0-9a-f]{64}`$/);
            if (mode == "1" && is1 && !is2) { print name, substr(f[2], 2, 64); }
            if (mode == "2" && is1 &&  is2) { print name, substr(f[3], 2, 64); }
            if (mode == "3" && !is1)        { print name; }
        }' "$DOC"
}
mapfile -t ROW1 < <(parse 1)
mapfile -t ROW2 < <(parse 2)
mapfile -t ROW3 < <(parse 3)

if [ "${#ROW1[@]}" -eq 0 ] || [ "${#ROW2[@]}" -eq 0 ] || [ "${#ROW3[@]}" -eq 0 ]; then
    say "表から読めた行数: §1=${#ROW1[@]} §2=${#ROW2[@]} §3=${#ROW3[@]}" >&2
    say "どれかが 0 件。表の書式が変わった可能性がある。検査できないので止める" >&2
    exit 2
fi

NG=0
CHECKED=0
declare -A DECLARED=()

check_sha() {  # check_sha <name> <expected> <section>
    local f="$DIR/$1" exp="$2" sec="$3" got
    DECLARED[$1]=1
    if [ ! -f "$f" ]; then
        say "欠落($sec): $1"; NG=$((NG+1)); return
    fi
    got="$(sha256sum "$f" | cut -d' ' -f1)"
    CHECKED=$((CHECKED+1))
    if [ "$got" != "$exp" ]; then
        say "乖離($sec): $1"
        say "    表   $exp"
        say "    現物 $got"
        NG=$((NG+1))
    fi
}

for r in "${ROW1[@]}"; do check_sha ${r} "§1無改変"; done
for r in "${ROW2[@]}"; do check_sha ${r} "§2申告済み乖離"; done
for n in "${ROW3[@]}"; do
    DECLARED[$n]=1
    CHECKED=$((CHECKED+1))
    [ -f "$DIR/$n" ] || { say "欠落(§3本repo産): $n"; NG=$((NG+1)); }
done

#  未申告の追加（tools/ ディレクトリと表そのものは除く）
while IFS= read -r n; do
    case "$n" in
        IMPORT_PROVENANCE.md) continue ;;
    esac
    if [ -z "${DECLARED[$n]:-}" ]; then
        say "未申告追加: $n（IMPORT_PROVENANCE.md のどの節にも載っていない）"
        NG=$((NG+1))
    fi
done < <(find "$DIR" -maxdepth 1 -type f -printf '%f\n' | sort)

[ "$CHECKED" -ge 1 ] || { say "検査できない: 比較が 0 件" >&2; exit 2; }

if [ "$NG" -ne 0 ]; then
    say "NG: 不一致 $NG 件（比較 $CHECKED 件）"
    say "  取り込み物を意図して変えたなら IMPORT_PROVENANCE.md へ申告すること（§2 の作法）"
    exit 1
fi
say "OK: 申告どおり（§1=${#ROW1[@]} §2=${#ROW2[@]} §3=${#ROW3[@]} / 比較 $CHECKED 件）"
exit 0
