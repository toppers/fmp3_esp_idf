#!/bin/bash
#
#  esp/eth/ の取り込み監査（段E・2026-08-15）
#  ==========================================
#  `esp/eth/IMPORT_PROVENANCE.md` の表に載っている sha256 と、実際のファイルを照合する。
#
#  【なぜ要るか】esp/eth/ の 29 本は P4 repo（実機 PASS 済み資産）からの**バイト同一の
#  取り込み**である。「移植元と同じものが動いている」という主張は、片方をこっそり直すと
#  黙って崩れる（ビルドは通ってしまう）。ここで止める。
#  同じ型の監査が本 repo には既に 2 本ある（a1_p4_chip_pristine_audit.sh /
#  a1_p4_tools_import_audit.sh）。
#
#  【改変を禁止しているのではない】表の「改変」列が `無` 以外の行は照合しない。
#  直す必要が出たら、表に理由を書いてから直すこと（黙って直すのを止めるための仕掛け）。
#
#  使い方: bash cmake/a1_p4_eth_import_audit.sh
#  終了コード: 0=全件一致 / 1=乖離あり
#
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
TBL="$REPO/esp/eth/IMPORT_PROVENANCE.md"

[ -f "$TBL" ] || { echo "[p4-eth-audit] 中止: 出典表が無い: $TBL" >&2; exit 1; }

ok=0; ng=0; skip=0
#  表の行は `| \`dst\` | \`src\` | 行 | \`sha\` | 改変 |`
while IFS= read -r line; do
    case "$line" in
        '| `esp/eth/'*) ;;
        *) continue ;;
    esac
    dst=$(echo "$line"  | awk -F'|' '{print $2}' | tr -d ' `')
    sha=$(echo "$line"  | awk -F'|' '{print $5}' | tr -d ' `')
    mod=$(echo "$line"  | awk -F'|' '{print $6}' | tr -d ' ')
    if [ "$mod" != "無" ]; then
        skip=$((skip+1)); continue
    fi
    f="$REPO/$dst"
    if [ ! -f "$f" ]; then
        echo "[p4-eth-audit] 欠落: $dst" >&2; ng=$((ng+1)); continue
    fi
    got=$(sha256sum "$f" | cut -d' ' -f1)
    if [ "$got" != "$sha" ]; then
        echo "[p4-eth-audit] 乖離: $dst" >&2
        echo "    表 $sha" >&2
        echo "    実 $got" >&2
        ng=$((ng+1))
    else
        ok=$((ok+1))
    fi
done < "$TBL"

if [ "$((ok+ng))" -eq 0 ]; then
    echo "[p4-eth-audit] 中止: 表から 1 行も読めなかった（表の書式が変わった？）" >&2
    exit 1
fi
if [ "$ng" -ne 0 ]; then
    echo "[p4-eth-audit] NG: 一致 $ok / 乖離 $ng / 改変申告により除外 $skip" >&2
    exit 1
fi
echo "[p4-eth-audit] OK: $ok 件（改変申告により除外 $skip 件）"
exit 0
