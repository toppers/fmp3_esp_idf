#!/bin/bash
#
#  段 7b-PC-impl（2026-08-18）: D-n 粒度の取込み監査が**実際に検査していること**の実演
#
#  ============================================================================
#  なぜ要るのか
#  ============================================================================
#  「rc=0 が出た」は**検査が効いていること**の証拠にならない。
#  検査対象が 0 件でも、比較が壊れていても、rc=0 は同じ顔で出る
#  （`verification-that-actually-verifies` の教訓）。
#  ⇒ **差が出るはずの場面で実際に差が出る**ことを実演する（positive control）。
#
#  やり方: 3 つの入力（差分・対応表・申告表）の**写しを一時ディレクトリに作り**、
#          そこを 1 箇所だけ壊して監査を撃つ。**本物のファイルは触らない。**
#
#  終了コード: 0=全ケース期待どおり / 1=期待どおりでないケースがある
#
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
AUD="$REPO/cmake/a1_p4_sdio_dn_audit.py"
SRC_DIFF="$REPO/esp/p4sdio/IMPORT_DIFF.txt"
SRC_MAP="$REPO/esp/p4sdio/IMPORT_DN_MAP.tsv"
SRC_DOC="$REPO/esp/p4sdio/IMPORT_PROVENANCE.md"

for f in "$AUD" "$SRC_DIFF" "$SRC_MAP" "$SRC_DOC"; do
	if [ ! -f "$f" ]; then
		echo "a1_p4_sdio_dn_selftest: 実演不能——入力が無い: $f" >&2
		exit 2
	fi
done

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

NG=0
CASES=0

#  $1=ケース名 $2=期待 rc（0 or 1）  以降は $TMP に作った 3 ファイルを使う
run_case() {
	local name="$1" want="$2" rc out
	CASES=$((CASES + 1))
	out="$(python3 "$AUD" "$TMP/diff.txt" "$TMP/map.tsv" "$TMP/doc.md" 2>&1)"
	rc=$?
	if [ "$want" = "0" ]; then
		if [ "$rc" -eq 0 ]; then
			echo "  PASS  $name（期待どおり rc=0）"
		else
			echo "  FAIL  $name（rc=$rc。合格するはずが落ちた）"
			echo "$out" | sed 's/^/        /'
			NG=$((NG + 1))
		fi
	else
		if [ "$rc" -eq 0 ]; then
			echo "  FAIL  $name（**rc=0。壊したのに検出しなかった＝監査が効いていない**）"
			NG=$((NG + 1))
		else
			echo "  PASS  $name（期待どおり rc=$rc）: $(echo "$out" | grep -m1 -E '^a1_p4_sdio_dn_audit: C[0-9]' | sed 's/^a1_p4_sdio_dn_audit: //')"
		fi
	fi
}

reset_copies() {
	cp "$SRC_DIFF" "$TMP/diff.txt"
	cp "$SRC_MAP"  "$TMP/map.tsv"
	cp "$SRC_DOC"  "$TMP/doc.md"
}

echo "a1_p4_sdio_dn_selftest: D-n 粒度監査の positive control"

#  ---- NC-0: 何も壊さない（合格するはず） ----
reset_copies
run_case "NC-0 無改変" 0

#  ---- PC-1: 対応表の 1 行の帰属（dn 列）を別の D-n へ書き換える ----
#        期待: C4（D-n 別 sha256 の不一致）
reset_copies
python3 - "$TMP/map.tsv" <<'PY'
import sys
p = sys.argv[1]
ls = open(p, encoding="utf-8").read().split("\n")
done = False
for i, ln in enumerate(ls):
    c = ln.split("\t")
    if len(c) == 6 and c[3] in ("ADD", "DEL") and c[4] == "D-6":
        c[4] = "D-7"
        ls[i] = "\t".join(c)
        done = True
        break
assert done, "D-6 の行が見つからない（対応表の書式が変わった？）"
open(p, "w", encoding="utf-8").write("\n".join(ls))
PY
run_case "PC-1 対応表の帰属を 1 行だけ D-6 -> D-7 へ" 1

#  ---- PC-2: 申告表から D-n を 1 件消す ----
#        期待: C3（未申告の乖離）
reset_copies
grep -v '^| `D-9` |' "$TMP/doc.md" > "$TMP/doc.md.new" && mv "$TMP/doc.md.new" "$TMP/doc.md"
run_case "PC-2 申告表から D-9 を 1 件消す" 1

#  ---- PC-3: 対応表の 1 行を消す ----
#        期待: C1（被覆の穴）
reset_copies
python3 - "$TMP/map.tsv" <<'PY'
import sys
p = sys.argv[1]
ls = open(p, encoding="utf-8").read().split("\n")
del ls[10]                      # 見出しでもなく末尾でもない適当な 1 行
open(p, "w", encoding="utf-8").write("\n".join(ls))
PY
run_case "PC-3 対応表の 1 行を消す" 1

#  ---- PC-4: 対応表の kind を書き換える ----
#        期待: C2（実 diff の行頭記号との不一致）
reset_copies
python3 - "$TMP/map.tsv" <<'PY'
import sys
p = sys.argv[1]
ls = open(p, encoding="utf-8").read().split("\n")
for i, ln in enumerate(ls):
    c = ln.split("\t")
    if len(c) == 6 and c[3] == "ADD":
        c[3] = "DEL"
        ls[i] = "\t".join(c)
        break
open(p, "w", encoding="utf-8").write("\n".join(ls))
PY
run_case "PC-4 対応表の kind を ADD -> DEL へ" 1

#  ---- PC-5: 差分の末尾に 1 行足す（＝取込み物が動いたのに対応表が古い形） ----
#        期待: C1（被覆が全長と合わない）
reset_copies
printf '+static void dummy_added_line(void) { }\n' >> "$TMP/diff.txt"
run_case "PC-5 差分に 1 行足す" 1

#  ---- PC-6: EXPECT_NONE の D-n に行を帰属させる（D-4 型のフラグが効くこと） ----
#        期待: C6
reset_copies
python3 - "$TMP/map.tsv" <<'PY'
import sys
p = sys.argv[1]
ls = open(p, encoding="utf-8").read().split("\n")
for i, ln in enumerate(ls):
    c = ln.split("\t")
    if len(c) == 6 and c[3] in ("ADD", "DEL") and c[4] == "D-5":
        c[4] = "D-4"
        ls[i] = "\t".join(c)
        break
open(p, "w", encoding="utf-8").write("\n".join(ls))
PY
run_case "PC-6 EXPECT_NONE の D-4 へ行を帰属させる" 1

#  ---- PC-7: 申告の行数だけを 1 ずらす（sha は正しいまま） ----
#        期待: C4（行数の不一致）
reset_copies
sed -i 's/^| `D-1` | `8` |/| `D-1` | `9` |/' "$TMP/doc.md"
run_case "PC-7 申告の行数を D-1 8 -> 9 へ" 1

#  ---- PC-8: 申告表を丸ごと空にする（検査不能を合格に読み替えないこと） ----
#        期待: rc=2（検査不能）。**rc=0 でなければ合格とする**
reset_copies
grep -v '^| `D-' "$TMP/doc.md" > "$TMP/doc.md.new" && mv "$TMP/doc.md.new" "$TMP/doc.md"
run_case "PC-8 申告表を丸ごと空にする" 1

echo "a1_p4_sdio_dn_selftest: $CASES ケース中 NG=$NG"
if [ "$NG" -ne 0 ]; then
	echo "a1_p4_sdio_dn_selftest: **NG あり**——監査が壊れている可能性がある" >&2
	exit 1
fi
echo "a1_p4_sdio_dn_selftest: ALL PASS"
exit 0
