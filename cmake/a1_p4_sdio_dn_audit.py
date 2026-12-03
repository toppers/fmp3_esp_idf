#!/usr/bin/env python3
#
#  段 7b-PC-impl（2026-08-18）: SDIO 取込み差分の **D-n 粒度**の監査
#
#  ============================================================================
#  なぜ要るのか（7f README §7-3 の欠落 (i)(ii) そのもの）
#  ============================================================================
#  `cmake/a1_p4_sdio_import_audit.sh` は `IMPORT_DIFF.txt`（505 行）を
#  **1 個の塊**として `cmp -s` する。よって言えるのは
#  「差分全体が記録済みの差分と等しいか」までである。
#  一方、改変の申告は `IMPORT_PROVENANCE.md` §3 に D-1, D-2, … と**散文**で並ぶ。
#  **機械はこの表を読んでいなかった。**
#  ⇒ `--record` を打った瞬間、「意図した変更」と「同時に紛れ込んだ本物の乖離」が
#    機械には区別できない塊になる。これが「録り直しは退行を隠す装置になり得る」の正体。
#
#  本スクリプトは、`cmake/a1_p4_chip_pristine_audit.sh` が持つ
#  「申告表を実際に読み、**未申告の乖離**と**申告の腐り**の 2 型を落とす」設計を、
#  ファイル単位ではなく **D-n 単位**へ移植したものである。
#
#  ============================================================================
#  読むもの（3 つ。どれが欠けても rc=2＝検査不能。合格に読み替えない）
#  ============================================================================
#    1. esp/p4sdio/IMPORT_DIFF.txt      … 正規化差分（出典 vs 取込み先）
#    2. esp/p4sdio/IMPORT_DN_MAP.tsv    … 「差分の何行目が D-n のどれか」の対応表
#    3. esp/p4sdio/IMPORT_PROVENANCE.md … §3-A の**機械可読**な申告表
#
#  ============================================================================
#  何を検査するか
#  ============================================================================
#   C1 被覆   … 対応表の行範囲が差分の 1..N を隙間・重複なく覆う（末尾も一致）
#   C2 記号   … 各行の kind（HUNK/CTX/ADD/DEL）が実際の行頭記号と一致する
#   C3 帰属   … ADD/DEL の行は必ず申告済みの D-n を持つ（**未申告の乖離**を落とす）
#               CTX/HUNK の行は D-n を持たない（構造行に意味を持たせない）
#   C4 一致   … D-n ごとの「変更行数」と「変更行を連結した sha256」が申告と一致する
#               （対応表の帰属を書き換えると必ずここで落ちる）
#   C5 腐り   … 申告に在って対応表に無い D-n を落とす（**申告の腐り**）
#   C6 空申告 … `EXPECT_NONE`（正規化で吸収されて diff に現れない D-n。実例は D-4）は
#               **行数 0 のときだけ**合格。行が付いたら落ちる。
#               ⇒ 「意図的なゼロ」を申告として書けるようにしつつ、
#                 「いつの間にか行が生えた」を見逃さない。
#   C7 非空   … 検査対象が 0 件のまま 0 を返さない（always-pass を作らない）
#
#  終了コード: 0=合格 / 1=不合格 / 2=検査不能
#
import hashlib
import re
import sys

SHA_RE = re.compile(r"^[0-9a-f]{64}$")
KINDS = ("HUNK", "CTX", "ADD", "DEL")
CHANGE_KINDS = ("ADD", "DEL")
#  区分（申告の性格。監査の判定には使わないが、表に必ず書かせる）
CLASSES = ("MOD", "NORM", "MECH", "ARTIFACT", "HOOK")


def die(msg, rc=2):
    sys.stderr.write("a1_p4_sdio_dn_audit: %s\n" % msg)
    sys.exit(rc)


def ng(msgs):
    for m in msgs:
        sys.stderr.write("a1_p4_sdio_dn_audit: %s\n" % m)
    sys.stderr.write(
        "a1_p4_sdio_dn_audit: 不合格——D-n 粒度の申告と現物が食い違っている。\n"
        "  対応表 esp/p4sdio/IMPORT_DN_MAP.tsv と\n"
        "  申告表 esp/p4sdio/IMPORT_PROVENANCE.md §3-A の両方を見直すこと。\n")
    sys.exit(1)


def read_lines(path):
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except OSError as e:
        die("読めない: %s (%s)" % (path, e))
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    return lines


def parse_map(path):
    rows = []
    for i, ln in enumerate(read_lines(path), start=1):
        if i == 1:
            if not ln.startswith("start_line\t"):
                die("対応表の見出し行が想定と違う: %s" % path)
            continue
        if not ln.strip():
            continue
        c = ln.split("\t")
        if len(c) != 6:
            die("対応表 %s:%d 列数が 6 でない (%d)" % (path, i, len(c)))
        try:
            start = int(c[0])
            end = int(c[1])
            hunk = int(c[2])
        except ValueError:
            die("対応表 %s:%d の数値列が数でない" % (path, i))
        kind = c[3]
        dn = c[4]
        if kind not in KINDS:
            die("対応表 %s:%d の kind が不正: %r" % (path, i, kind))
        if start > end:
            die("対応表 %s:%d の範囲が逆: %d..%d" % (path, i, start, end))
        rows.append((start, end, hunk, kind, dn, i))
    if not rows:
        die("対応表が空: %s" % path)
    return rows


def parse_decl(path):
    """IMPORT_PROVENANCE.md の機械可読な申告表（§3-A）を読む。

    行の形: | `D-n` | `<行数>` | `<64hex>` or `EXPECT_NONE` | `<区分>` |
    """
    decl = {}
    order = []
    for i, ln in enumerate(read_lines(path), start=1):
        if not ln.lstrip().startswith("|"):
            continue
        cells = [x.strip() for x in ln.strip().strip("|").split("|")]
        if len(cells) < 4:
            continue
        f = cells[:4]
        if not re.match(r"^`D-\d+`$", f[0]):
            continue
        if not re.match(r"^`\d+`$", f[1]):
            continue
        v = f[2].strip("`")
        if not (SHA_RE.match(v) or v == "EXPECT_NONE"):
            continue
        cls = f[3].strip("`")
        if cls not in CLASSES:
            die("申告表 %s:%d の区分が不正: %r（許すのは %s）"
                % (path, i, cls, "/".join(CLASSES)))
        name = f[0].strip("`")
        if name in decl:
            die("申告表 %s:%d の D-n が重複: %s" % (path, i, name))
        decl[name] = {"n": int(f[1].strip("`")), "sha": v, "cls": cls, "line": i}
        order.append(name)
    if not decl:
        die("申告表 %s に機械可読な §3-A の行が 1 件も無い（書式を疑うこと）" % path)
    return decl, order


def main():
    if len(sys.argv) != 4:
        die("usage: a1_p4_sdio_dn_audit.py <IMPORT_DIFF.txt> <IMPORT_DN_MAP.tsv> "
            "<IMPORT_PROVENANCE.md>")
    diff_path, map_path, doc_path = sys.argv[1:4]

    diff = read_lines(diff_path)
    ndiff = len(diff)
    if ndiff == 0:
        die("差分が空: %s" % diff_path)
    rows = parse_map(map_path)
    decl, order = parse_decl(doc_path)

    errs = []

    #  ---- C1: 被覆（隙間・重複・末尾） ----
    expect = 1
    for (start, end, _hunk, _kind, _dn, srcln) in rows:
        if start != expect:
            errs.append("C1 被覆の穴/重複: 対応表 %s:%d は %d 行目から始まるが、"
                        "直前までで %d 行目まで覆えている"
                        % (map_path, srcln, start, expect - 1))
        expect = end + 1
    if expect - 1 != ndiff:
        errs.append("C1 被覆が差分の全長と合わない: 対応表は %d 行まで / 差分は %d 行"
                    % (expect - 1, ndiff))

    #  ---- C2/C3: 記号と帰属 ----
    #  帰属した変更行を D-n ごとに集める（C4 の材料）
    per_dn = {}
    n_change = 0
    n_ctx = 0
    n_hunk = 0
    for (start, end, _hunk, kind, dn, srcln) in rows:
        for k in range(start, end + 1):
            if k < 1 or k > ndiff:
                continue                        # C1 が既に報告している
            ln = diff[k - 1]
            if ln.startswith("@@"):
                actual = "HUNK"
            elif ln.startswith("+"):
                actual = "ADD"
            elif ln.startswith("-"):
                actual = "DEL"
            elif ln.startswith(" ") or ln == "":
                actual = "CTX"
            else:
                actual = "?"
            if actual != kind:
                errs.append("C2 記号の不一致: 差分 %d 行目は %s だが対応表 %s:%d は %s"
                            % (k, actual, map_path, srcln, kind))
                continue
            if kind in CHANGE_KINDS:
                n_change += 1
                if dn == "":
                    errs.append("C3 未申告の乖離: 差分 %d 行目（%s）に D-n の帰属が無い"
                                % (k, kind))
                    continue
                if dn not in decl:
                    errs.append("C3 未申告の乖離: 差分 %d 行目は %s に帰属しているが、"
                                "IMPORT_PROVENANCE.md §3-A に %s の申告が無い"
                                % (k, dn, dn))
                    continue
                per_dn.setdefault(dn, []).append(ln)
            else:
                if kind == "CTX":
                    n_ctx += 1
                else:
                    n_hunk += 1
                if dn != "":
                    errs.append("C3 構造行に D-n が付いている: 差分 %d 行目（%s）→ %s"
                                % (k, kind, dn))

    #  ---- C4/C6: D-n ごとの行数と sha256 ----
    for name in order:
        d = decl[name]
        got_lines = per_dn.get(name, [])
        got_n = len(got_lines)
        if d["sha"] == "EXPECT_NONE":
            #  C6: 正規化で吸収されて diff に現れない D-n（実例 D-4）
            if d["n"] != 0:
                errs.append("C6 %s は EXPECT_NONE なのに申告行数が %d（0 でなければならない）"
                            % (name, d["n"]))
            if got_n != 0:
                errs.append("C6 %s は EXPECT_NONE（diff に現れない申告）なのに、"
                            "対応表は %d 行を帰属させている。"
                            "正規化が変わったか、帰属が誤っている" % (name, got_n))
            continue
        if got_n == 0:
            #  C5: 申告の腐り
            errs.append("C5 申告の腐り: %s は %d 行と申告されているが、対応表に 1 行も無い。"
                        "（意図的に 0 行なら sha 欄を EXPECT_NONE にすること）"
                        % (name, d["n"]))
            continue
        if got_n != d["n"]:
            errs.append("C4 行数の不一致: %s 申告=%d 実測=%d" % (name, d["n"], got_n))
        blob = ("\n".join(got_lines) + "\n").encode("utf-8")
        got_sha = hashlib.sha256(blob).hexdigest()
        if got_sha != d["sha"]:
            errs.append("C4 sha256 の不一致: %s\n    申告 %s\n    実測 %s"
                        % (name, d["sha"], got_sha))

    #  対応表に在って申告に無い D-n（C3 で個別に出しているが、要約も出す）
    for name in sorted(per_dn):
        if name not in decl:
            errs.append("C3 %s は対応表に在るが §3-A に申告が無い" % name)

    #  ---- C7: always-pass を作らない ----
    if n_change == 0:
        die("C7 検査した変更行が 0 件。対応表かパスの指定を疑うこと")
    if len(decl) == 0:
        die("C7 申告が 0 件")

    if errs:
        ng(errs)

    n_none = sum(1 for k in decl if decl[k]["sha"] == "EXPECT_NONE")
    print("a1_p4_sdio_dn_audit: 合格（差分 %d 行 = ハンク %d + 文脈 %d + 変更 %d / "
          "D-n %d 件（うち EXPECT_NONE %d 件）を行数と sha256 で照合）"
          % (ndiff, n_hunk, n_ctx, n_change, len(decl), n_none))
    return 0


if __name__ == "__main__":
    sys.exit(main())
