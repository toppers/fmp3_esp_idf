#!/bin/bash
#
#  段 7a（2026-08-16）: SDIO ホストドライバの**取込み監査**
#
#  何をするか
#    `esp/p4sdio/p4sdio_host.c` は P4 repo の `wifi_p4_module/sdio_host/fmp3_sdmmc.c`
#    からの取込みである。「参考にした」ではなく「どこから何を持ってきて**何を変えたか**」
#    を機械に見張らせる。
#
#  ============================================================================
#  2026-08-16（判断点 C 第 2 段）: **2 段構えにした**
#  ============================================================================
#  旧版は出典 repo（`~/TOPPERS/ESP32/esp32_p4`、参照専用で凍結中）を**必ず読む**
#  設計で、出典が無い機械では rc=2（検査不能）＝**検査そのものが消えていた**。
#  出典 repo を将来廃止できるようにするため、検査の正を repo 内へ移す:
#
#    (1) **基準照合**（常に実行・これが正）
#        `esp/p4sdio/IMPORT_BASELINE.txt` に固定した sha256 と現物を突き合わせる。
#        見るもの: 取込み先 2 本（`p4sdio_host.{c,h}`）と、
#                  申告済み差分の記録（`IMPORT_DIFF.txt`）。
#        ⇒ 出典が無くても「取込み物が申告した状態から動いていない」ことは言える。
#    (2) **出典突合**（出典が在れば実行・無ければ skip）
#        従来どおり、出典の sha256 と正規化差分を実際に採り直して照合する。
#
#  **skip を黙って合格に読み替えない。** 出力は必ず
#    `基準照合=合格（N 件） / 出典突合=合格 …` あるいは `… / 出典突合=skip …`
#  の形にし、どちらを実施したかを呼出し側（CMake）にも見せる。
#
#  なぜ「基準」が信用できるのか（採取の正しさ）
#    基準は**出典 repo が在るこの機械で、(2) の出典突合が合格した状態から**採った
#    （`非公開作業記録/20260816-p4-decision-c-selfcontain/logs/before-sdio.txt` が採取前の
#     rc=0 を残している）。以後 (1) は「その合格状態から動いていないこと」を測る。
#
#  ============================================================================
#  2026-08-18（段 7b-PC-impl）: **3 段構えにした**——D-n 粒度の照合を足す
#  ============================================================================
#  (1)(2) が言えるのは「差分**全体**が記録どおりか」までで、**改変単位（D-n）では
#  何も言えなかった**。よって `--record` を打つと「意図した変更」と
#  「同時に紛れ込んだ本物の乖離」が 1 個の塊に溶ける（7f README §7-3 欠落(i)）。
#
#    (3) **D-n 照合**（常に実行）
#        `cmake/a1_p4_sdio_dn_audit.py` が
#          IMPORT_DIFF.txt（差分）× IMPORT_DN_MAP.tsv（行→D-n の対応表）
#          × IMPORT_PROVENANCE.md §3-A（機械可読の申告表）
#        を突き合わせ、**未申告の乖離**と**申告の腐り**を D-n 単位で落とす。
#        この検査が実際に効いていることの実演は
#        `bash cmake/a1_p4_sdio_dn_selftest.sh`（positive control 8 種）。
#
#  **`--record` を打ったら (3) は必ず落ちる**（差分が変われば D-n 別 sha が動く）。
#  それが狙いである: 録り直しは「どの D-n がどう動いたか」を申告し直すまで完了しない。
#
#  終了コード
#    0 … 合格（基準照合・D-n 照合が合格。出典突合は合格または skip）
#    1 … 不合格（基準照合／D-n 照合／出典突合のいずれかの不一致）
#    2 … **監査そのものが実行不能**（基準ファイルが無い・壊れている）。合格ではない。
#
#  使い方
#    bash cmake/a1_p4_sdio_import_audit.sh                     … 監査
#    bash cmake/a1_p4_sdio_import_audit.sh --record            … 正規化差分を録り直す（要出典）
#    bash cmake/a1_p4_sdio_import_audit.sh --record-baseline   … repo 内基準を録り直す
#    bash cmake/a1_p4_sdio_dn_selftest.sh                      … (3) の positive control
#
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
. "$REPO/cmake/a1_p4_import_baseline.sh"

TAG="a1_p4_sdio_import_audit"
SRC_REPO="${A1_P4_SRC_REPO:-$HOME/TOPPERS/ESP32/esp32_p4}"
SRC_C="$SRC_REPO/wifi_p4_module/sdio_host/fmp3_sdmmc.c"
SRC_H="$SRC_REPO/wifi_p4_module/sdio_host/fmp3_sdmmc.h"
DST_C="$REPO/esp/p4sdio/p4sdio_host.c"
DST_H="$REPO/esp/p4sdio/p4sdio_host.h"
REC="$REPO/esp/p4sdio/IMPORT_DIFF.txt"
BASE="$REPO/esp/p4sdio/IMPORT_BASELINE.txt"
DNMAP="$REPO/esp/p4sdio/IMPORT_DN_MAP.tsv"
DOC="$REPO/esp/p4sdio/IMPORT_PROVENANCE.md"
DNAUD="$REPO/cmake/a1_p4_sdio_dn_audit.py"

#  基準に載せる取込み物（repo ルート相対）
BASE_FILES=(
	"esp/p4sdio/p4sdio_host.c"
	"esp/p4sdio/p4sdio_host.h"
	"esp/p4sdio/IMPORT_DIFF.txt"
)

#  記録済みの出典 sha256（出典突合の要。出典が動いたらここも更新して差分を採り直す）
SRC_C_SHA="338fd73978a410d3746ee3bbe29a7f444e6fe06f04da60aab7a4f5fc90e0a796"
SRC_H_SHA="51056ec24d233d1c125df8bb4167599e2ee52ab3304a43379e16cb77a5b780c1"

if [ "${1:-}" = "--record-baseline" ]; then
	baseline_record "$BASE" "$REPO" "${BASE_FILES[@]}"
	exit $?
fi

#  ---------------------------------------------------------------------------
#  (1) 基準照合（常に実行・これが正）
#  ---------------------------------------------------------------------------
if [ "${1:-}" != "--record" ]; then
	baseline_verify "$BASE" "$REPO" "$TAG"
	rc=$?
	[ "$rc" -eq 0 ] || exit "$rc"
	base_msg="基準照合=合格（${BASELINE_N} 件）"
else
	base_msg="基準照合=skip（--record）"
fi

#  ---------------------------------------------------------------------------
#  (3) D-n 照合（常に実行。--record のときだけ後回し＝録り直した差分で照合する）
#  ---------------------------------------------------------------------------
dn_verify() {
	if [ ! -f "$DNAUD" ] || [ ! -f "$DNMAP" ]; then
		echo "$TAG: **検査不能**——D-n 照合の入力が無い（$DNAUD / $DNMAP）" >&2
		return 2
	fi
	dn_msg="$(python3 "$DNAUD" "$REC" "$DNMAP" "$DOC" 2>&1)"
	dn_rc=$?
	if [ "$dn_rc" -ne 0 ]; then
		printf '%s\n' "$dn_msg" >&2
		return "$dn_rc"
	fi
	dn_msg="${dn_msg#a1_p4_sdio_dn_audit: }"
	return 0
}

if [ "${1:-}" != "--record" ]; then
	dn_verify
	rc=$?
	[ "$rc" -eq 0 ] || exit "$rc"
	dn_out="D-n 照合=${dn_msg}"
else
	dn_out="D-n 照合=後回し（--record）"
fi

#  ---------------------------------------------------------------------------
#  (2) 出典突合（出典が在れば実行・無ければ skip）
#  ---------------------------------------------------------------------------
if [ ! -f "$SRC_C" ] || [ ! -f "$SRC_H" ]; then
	if [ "${1:-}" = "--record" ]; then
		echo "$TAG: --record には出典が要る（無い: $SRC_C）" >&2
		exit 2
	fi
	echo "$TAG: $base_msg / $dn_out / 出典突合=skip（出典がこの機械に無い: $SRC_REPO）"
	echo "  （出典 repo は参照専用の別 repo。無い機械では出典突合を実施できない。"
	echo "    基準照合は実施済みであり、取込み物が申告状態から動いていないことは確かめた。）"
	exit 0
fi

got_c="$(sha256sum "$SRC_C")"; got_c="${got_c%% *}"
got_h="$(sha256sum "$SRC_H")"; got_h="${got_h%% *}"
if [ "$got_c" != "$SRC_C_SHA" ] || [ "$got_h" != "$SRC_H_SHA" ]; then
	echo "$TAG: 不合格——出典の sha256 が記録と違う" >&2
	echo "  fmp3_sdmmc.c 記録=$SRC_C_SHA 実測=$got_c" >&2
	echo "  fmp3_sdmmc.h 記録=$SRC_H_SHA 実測=$got_h" >&2
	echo "  出典が動いた。申告（IMPORT_PROVENANCE.md）を見直して差分を採り直すこと。" >&2
	exit 1
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

python3 "$REPO/cmake/a1_p4_sdio_normalize.py" "$SRC_C" "$SRC_H" > "$tmp/src.txt" || exit 1
python3 "$REPO/cmake/a1_p4_sdio_normalize.py" "$DST_C" "$DST_H" > "$tmp/dst.txt" || exit 1

diff -u "$tmp/src.txt" "$tmp/dst.txt" > "$tmp/diff.txt"
#  diff は差があると 1 を返す。**差があるのが正常**なので終了コードは見ない。
#  ヘッダ行（タイムスタンプ・一時パス）は毎回変わるので落とす
grep -v -E '^(---|\+\+\+) ' "$tmp/diff.txt" > "$tmp/diff_nohdr.txt"

if [ "${1:-}" = "--record" ]; then
	cp "$tmp/diff_nohdr.txt" "$REC"
	echo "$TAG: 記録した: $REC ($(wc -l < "$REC") 行)"
	echo "  ※ 差分を録り直したら **--record-baseline も走らせること**（基準が古くなる）。"
	echo "  ※ さらに **D-n 対応表（$DNMAP）と申告表（IMPORT_PROVENANCE.md §3-A）も"
	echo "     更新すること**。下の D-n 照合が落ちている間は録り直しは完了していない。"
	dn_verify
	dn_rc=$?
	if [ "$dn_rc" -eq 0 ]; then
		echo "$TAG: D-n 照合=${dn_msg}"
	else
		echo "$TAG: **D-n 照合は不合格のまま**（rc=$dn_rc）。上の指摘を潰すこと。" >&2
	fi
	exit 0
fi

if [ ! -f "$REC" ]; then
	echo "$TAG: 記録が無い: $REC" >&2
	echo "  初回は次で作る: bash cmake/a1_p4_sdio_import_audit.sh --record" >&2
	exit 1
fi

if ! cmp -s "$tmp/diff_nohdr.txt" "$REC"; then
	echo "$TAG: 不合格——正規化差分が記録と違う" >&2
	echo "  記録: $REC" >&2
	diff -u "$REC" "$tmp/diff_nohdr.txt" | head -60 >&2
	echo "  意図した変更なら --record で採り直し、IMPORT_PROVENANCE.md も更新すること。" >&2
	exit 1
fi

echo "$TAG: $base_msg / $dn_out / 出典突合=合格（出典 sha 一致・正規化差分が記録と同一: $(wc -l < "$REC") 行）"
exit 0
