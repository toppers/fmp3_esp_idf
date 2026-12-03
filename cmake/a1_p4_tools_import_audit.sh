#!/bin/bash
#
#  ESP32-P4 段2: tools/ の「バイト同一で取り込んだ」ファイルが変わっていないことの監査
#  ------------------------------------------------------------------------------
#  なぜ要るか:
#    fmp3/target/m5stamp_esp32p4_gcc/tools/{fmp_app,fmp_loader} の 7 本は
#    svn からの**バイト同一の取り込み**である。ここを 1 行直しても**ビルドは通る**ので、
#    「上流と同じものを使っている」という段2 の前提（AC-1）が黙って崩れる。
#    それを止める。
#
#  なぜ svn ツリーと直接比べないか:
#    svn 作業コピー（~/TOPPERS/fmp3_3.4）は**この機械にしか無い**。それを検査の
#    前提にすると、他の機械では検査が「対象なし＝成功」に化ける（always-pass）。
#    よって **repo 内に固定した sha256 の表**（tools/IMPORT_PROVENANCE.md）と突き合わせる。
#    表そのものが repo に追跡されているので、表を書き換える改変はコミットに現れる。
#
#  使い方:
#    bash cmake/a1_p4_tools_import_audit.sh [<tools-dir>]
#      既定 <tools-dir> = <repo>/fmp3/target/m5stamp_esp32p4_gcc/tools
#  終了コード: 0=一致 / 1=不一致・欠落 / 2=検査できない（表が読めない等）
#
set -u

HERE="$(cd "$(dirname "$0")" && pwd -P)"
REPO="$(cd "$HERE/.." && pwd -P)"
TOOLS="${1:-$REPO/fmp3/target/m5stamp_esp32p4_gcc/tools}"
DOC="$TOOLS/IMPORT_PROVENANCE.md"

say() { echo "[p4-tools-audit] $*"; }

[ -d "$TOOLS" ] || { say "tools ディレクトリが無い: $TOOLS" >&2; exit 2; }
[ -f "$DOC" ]   || { say "出典表が無い: $DOC" >&2; exit 2; }

#  表から「| `path` | `sha256` |」の行を拾う。
#  重要: 0 件なら止める（表の書式が変わって空振りしたのを「合格」にしない）
mapfile -t ROWS < <(sed -n 's/^| *`\([^`]*\)` *| *`\([0-9a-f]\{64\}\)` *|.*$/\1 \2/p' "$DOC")
if [ "${#ROWS[@]}" -eq 0 ]; then
    say "出典表から 1 件も読めなかった（$DOC の書式が変わった？）。検査できないので止める" >&2
    exit 2
fi

bad=0; miss=0
for r in "${ROWS[@]}"; do
    p="${r%% *}"; want="${r##* }"
    f="$TOOLS/$p"
    if [ ! -f "$f" ]; then
        say "欠落: $p" >&2; miss=$((miss+1)); continue
    fi
    got="$(sha256sum "$f" | cut -d' ' -f1)"
    if [ "$got" != "$want" ]; then
        say "乖離: $p" >&2
        say "  期待 $want" >&2
        say "  実測 $got" >&2
        bad=$((bad+1))
    fi
done

if [ $((bad+miss)) -ne 0 ]; then
    say "NG: 乖離=$bad 欠落=$miss（検査 ${#ROWS[@]} 件）" >&2
    say "svn から取り込んだファイルは編集しない約束である（tools/IMPORT_PROVENANCE.md）。" >&2
    say "上流へ意図的に追随したのなら、IMPORT_PROVENANCE.md の sha256 と理由も更新すること。" >&2
    exit 1
fi
say "OK: ${#ROWS[@]} 件が出典表の sha256 と一致"
exit 0
