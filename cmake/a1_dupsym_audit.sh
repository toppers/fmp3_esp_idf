#!/bin/bash
#
#  C-1: ステージング済み .o の「重複グローバル定義」監査（2026-07-29）
#
#  使い方: a1_dupsym_audit.sh <NM> <OBJDIR> <ALLOWFILE>
#    NM        … xtensa 用 nm のフルパス
#    OBJDIR    … a1_xip_build.cmake がステージングした objs/
#    ALLOWFILE … 許容リスト（1 行 1 シンボル。'#' 以降はコメント）
#
#  終了コード: 0=重複なし（許容分を除く） / 1=重複あり / 2 以上=監査そのものの失敗
#
#  ------------------------------------------------------------------
#  なぜ要るか（「リンカが捕まえる」は成立していない）
#  ------------------------------------------------------------------
#  最終リンクには `-Wl,--allow-multiple-definition` が **常に** 付いている
#  （`cmake/a1_xip_build.cmake` の link_xip）。⇒ **多重定義があっても ld は黙る。**
#  ld は先に現れた定義を採り、順序は `ls objs/*.o` のアルファベット順で決まる。
#  ⇒ 「リンクログに multiple definition が 0 件」は、多重定義**については無情報**である。
#
#  合成構成（m5＋Wi-Fi）では m5 のミニシム 36 記号を `#ifndef M5_USE_ESP_SHIM` で
#  落として esp/shim へ一本化した。このゲートを 1 本付け忘れても、現状は
#  **黙って通り、どちらが生き残るかはファイル名の綴り次第**になる。本監査はそこを塞ぐ。
#
#  ------------------------------------------------------------------
#  この監査が見ないもの（過大に読まないための明示）
#  ------------------------------------------------------------------
#  - ステージングされた .o **同士**だけを見る。blob 側アーカイブ
#    （libnet80211.a・libpp.a・libbt.a 等）や libgcc/libc との重複は**見ていない**。
#  - ROM リンカスクリプトが PROVIDE する記号は .o に定義が無いので**現れない**。
#  - 弱シンボル（W/V）と common（C）は**除外する**。C++ の inline/template/vtable は
#    弱シンボルで、重複は言語仕様上正当だからである。逆に言えば、
#    ここに出るのは「強い定義が 2 つ以上」＝**本物の多重定義だけ**である。
#
set -u

NM="${1:?usage: a1_dupsym_audit.sh <NM> <OBJDIR> <ALLOWFILE>}"
OBJDIR="${2:?}"
ALLOW="${3:-}"

#  ---- fail-closed の前提点検（「検査が走らなかった」を「合格」にしない）----
if [ ! -x "$NM" ]; then
    echo "重複定義監査: nm が実行できない: $NM" >&2
    exit 2
fi
if [ ! -d "$OBJDIR" ]; then
    echo "重複定義監査: OBJDIR が無い: $OBJDIR" >&2
    exit 2
fi

cd "$OBJDIR" || exit 2
shopt -s nullglob
objs=(*.o)
if [ "${#objs[@]}" -eq 0 ]; then
    echo "重複定義監査: $OBJDIR に .o が 1 つも無い（検査対象ゼロを合格にしない）" >&2
    exit 2
fi

TMP="$(mktemp)" || exit 2
trap 'rm -f "$TMP" "$TMP.dup" "$TMP.allow"' EXIT

#  ---- 全 .o の「強いグローバル定義」を (symbol, file) で列挙 ----
#  nm を 1 つでも失敗させたまま続けない（前段の失敗を 0 件に化けさせないため）。
for o in "${objs[@]}"; do
    if ! "$NM" -g --defined-only "$o" > "$TMP.one" 2>"$TMP.err"; then
        echo "重複定義監査: nm 失敗: $o" >&2
        sed 's/^/    /' "$TMP.err" >&2
        rm -f "$TMP.one" "$TMP.err"
        exit 2
    fi
    #  行は "<addr> <type> <name>"（addr 欠落なら "<type> <name>"）。
    #  型: T/D/B/R/A/G/S = 強い定義。W/V = 弱、C = common → 除外。
    awk -v f="$o" '{ t = $(NF-1); n = $NF; if (t ~ /^[TDBRAGS]$/) print n, f }' "$TMP.one"
done | sort -u > "$TMP"
rm -f "$TMP.one" "$TMP.err"

#  ---- 同名を 2 ファイル以上が定義しているものを抽出 ----
awk '{ c[$1]++; s[$1] = s[$1] " " $2 } END { for (n in c) if (c[n] > 1) print n s[n] }' "$TMP" \
    | sort > "$TMP.dup"

#  ---- 許容リストを引く ----
if [ -n "$ALLOW" ] && [ -f "$ALLOW" ]; then
    sed 's/#.*//' "$ALLOW" | awk 'NF { print $1 }' | sort -u > "$TMP.allow"
else
    : > "$TMP.allow"
fi

#  `awk 'NR==FNR{...}'` は使わない。許容リストが**空のとき**、第 1 ファイルの
#  レコードが 0 件なので第 2 ファイルを読んでいる間も NR==FNR が真のままになり、
#  **重複を全部「許容」に落として rc=0 を返す**＝ always-pass になる
#  （2026-07-29 に実際にこれを書いて、s3-ble の重複 1 件を検出しながら合格を返した）。
#  ⇒ FILENAME で明示的に判別する。
REMAIN="$(awk -v af="$TMP.allow" 'FILENAME==af { a[$1]=1; next } !($1 in a)' "$TMP.allow" "$TMP.dup")"

NDUP="$(wc -l < "$TMP.dup")"
NALLOW="$(wc -l < "$TMP.allow")"
echo "重複定義監査: .o=${#objs[@]} 個 / 強い定義 $(wc -l < "$TMP") 件 / 重複 ${NDUP} 件 / 許容 ${NALLOW} 件"

if [ -n "$REMAIN" ]; then
    echo "重複定義監査 FAIL — 許容リストに無い多重定義がある:" >&2
    echo "$REMAIN" | sed 's/^/    /' >&2
    exit 1
fi
exit 0
