#!/usr/bin/env python3
#
#  段 7b-PC-impl（2026-08-18）: D-n 対応表の**機械的な貼り直し**
#
#  ============================================================================
#  なぜ要るのか
#  ============================================================================
#  `IMPORT_DN_MAP.tsv` は「差分の何行目が D-n のどれか」を行番号で持つ。
#  取込み物を改変して `--record` を打つと差分の行番号が全部ずれるので、
#  対応表は**毎回作り直し**になる。これを手で作り直すのは事故の元である
#  （prep §4-1 で実際に 3 箇所のギャップを作った。prep §5-3 が
#   「手作業を繰り返すのは事故の元」と名指しした課題そのもの）。
#
#  本スクリプトは、旧差分と新差分を difflib で突き合わせ、
#  **変わっていない行の帰属をそのまま持ち越す**。新しく現れた行だけを
#  `?`（未記入）として残すので、人間が見るのは**本当に新しい行だけ**になる。
#
#  ============================================================================
#  これは「検証」ではない（先に書く）
#  ============================================================================
#  貼り直しが正しいことを保証するのは本スクリプトではなく、
#  **`a1_p4_sdio_dn_audit.py` の C1..C7 と、
#    「変えていない D-n の sha256 が貼り直しの前後で一致すること」**である。
#  貼り直し器が壊れていれば sha が動くので、その 1 点で見張る。
#
#  使い方:
#    python3 cmake/a1_p4_sdio_dn_rebase.py <旧diff> <旧map> <新diff> > <新map>
#    → `?` が残っている行を埋めてから a1_p4_sdio_dn_audit.py を撃つ
#
import difflib
import sys

UNASSIGNED = "?"
NOTE_NEW = "**要記入**（本段で新しく現れた行）"


def read_lines(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    return lines


def kind_of(ln):
    if ln.startswith("@@"):
        return "HUNK"
    if ln.startswith("+"):
        return "ADD"
    if ln.startswith("-"):
        return "DEL"
    return "CTX"


def expand_map(path, ndiff):
    """対応表を「1 行 1 エントリ」へ展開する。"""
    per = [None] * (ndiff + 1)
    rows = read_lines(path)
    if not rows or not rows[0].startswith("start_line\t"):
        sys.exit("旧 map の見出しが想定と違う: %s" % path)
    for ln in rows[1:]:
        if not ln.strip():
            continue
        c = ln.split("\t")
        if len(c) != 6:
            sys.exit("旧 map の列数が 6 でない: %r" % ln[:60])
        s, e = int(c[0]), int(c[1])
        for k in range(s, e + 1):
            if k <= ndiff:
                per[k] = (c[3], c[4], c[5])     # kind, dn, note
    return per


def main():
    if len(sys.argv) != 4:
        sys.exit("usage: a1_p4_sdio_dn_rebase.py <old_diff> <old_map> <new_diff>")
    old_diff = read_lines(sys.argv[1])
    old_per = expand_map(sys.argv[2], len(old_diff))
    new_diff = read_lines(sys.argv[3])

    #  新差分の各行に (dn, note) を割り当てる
    attr = [None] * (len(new_diff) + 1)
    sm = difflib.SequenceMatcher(None, old_diff, new_diff, autojunk=False)
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag != "equal":
            continue
        for off in range(i2 - i1):
            src = old_per[i1 + off + 1]
            if src is None:
                continue
            attr[j1 + off + 1] = (src[1], src[2])

    n_new = 0
    out = []
    hunk = 0
    for k, ln in enumerate(new_diff, start=1):
        kind = kind_of(ln)
        if kind == "HUNK":
            hunk += 1
        a = attr[k]
        if a is None:
            dn, note = (UNASSIGNED, NOTE_NEW)
            n_new += 1
        else:
            dn, note = a
        #  構造行に D-n を持たせない／変更行に空の D-n を残さない
        if kind in ("HUNK", "CTX"):
            dn = ""
        elif dn == "":
            dn = UNASSIGNED
            n_new += 1
        out.append((k, k, hunk, kind, dn, note))

    #  連続する同一属性をまとめる
    merged = []
    for row in out:
        if merged:
            p = merged[-1]
            if (p[2], p[3], p[4], p[5]) == (row[2], row[3], row[4], row[5]) \
                    and p[1] + 1 == row[0]:
                merged[-1] = (p[0], row[1], p[2], p[3], p[4], p[5])
                continue
        merged.append(row)

    sys.stdout.write("start_line\tend_line\thunk_id\tkind\tdn\tnote\n")
    for r in merged:
        sys.stdout.write("%d\t%d\t%d\t%s\t%s\t%s\n" % r)
    sys.stderr.write("a1_p4_sdio_dn_rebase: 旧 %d 行 -> 新 %d 行 / 未記入 %d 行 / 表 %d 行\n"
                     % (len(old_diff), len(new_diff), n_new, len(merged)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
