#!/bin/bash
#
#  段7b 取込み監査（7a の `a1_p4_sdio_import_audit.sh` と同型・fail-closed）
#
#  何を見るか
#    (1) 出典（P4 repo・読み取り専用）の sha256 が記録どおりであること
#        ——出典が動いたら、こちらの「取り込んだ」は古い話になる。
#    (2) **上流ヘッダ 6 本は 1 バイトも変えていない**こと（契約の正本なので
#        改変を許さない。sha256 の完全一致で見る）。
#    (3) 適合層 4 本の**正規化差分が記録と一致する**こと
#        （申告した改名 D-1 だけを吸収し、D-2..D-8 は差分として残る）。
#
#  ============================================================================
#  2026-08-16（判断点 C 第 2 段）: **2 段構えにした**
#  ============================================================================
#  旧版は出典 repo が無い機械では rc=2（検査不能）＝**検査そのものが消えていた**。
#  検査の正を repo 内へ移す（理由と設計は `cmake/a1_p4_import_baseline.sh` 冒頭）:
#
#    (1) **基準照合**（常に実行・これが正）
#        `esp/p4hosted/IMPORT_BASELINE.txt` の sha256 と現物を突き合わせる
#        （上流ヘッダ 6・適合層 4・差分の記録 1 ＝ 11 件）。
#    (1') **上流無改変の repo 内証明**（常に実行）
#        上流ヘッダは「出典とバイト同一で取り込む」約束なので、
#        **取込み先の sha256 が本台本に記録した出典 sha256 と一致する**ことを見る。
#        出典が無くても (2) のゲート 3 と同じことが言える。
#        基準ファイルと本台本の 2 つの記録が独立に一致を要求するので、
#        片方だけ書き換えても素通りしない。
#    (2) **出典突合**（出典が在れば実行・無ければ skip）
#        従来どおり、出典の sha256 と適合層の正規化差分を採り直して照合する。
#
#  **skip を黙って合格に読み替えない。** 出力に「基準照合=…／出典突合=…」を必ず出す。
#
#  終了コード
#    0 … 合格（基準照合が合格。出典突合は合格または skip）
#    1 … 不合格
#    2 … **監査そのものが実行不能**（基準ファイルが無い・壊れている）。合格ではない。
#
#  使い方
#    bash cmake/a1_p4_hosted_import_audit.sh                    … 監査
#    bash cmake/a1_p4_hosted_import_audit.sh --record           … 正規化差分を録り直す（要出典）
#    bash cmake/a1_p4_hosted_import_audit.sh --record-baseline  … repo 内基準を録り直す
#
#  【7a からの修正】7a の同型台本は「記録が無い」ゲートが `--record` 分岐より
#  **前**にあり、新規取込み時に `--record` を促されても実行できない
#  （鶏と卵）状態だった。ここでは `--record` を先に処理する。
#
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
. "$REPO/cmake/a1_p4_import_baseline.sh"

TAG="a1_p4_hosted_import_audit"
SRC_REPO="${A1_P4_SRC_REPO:-$HOME/TOPPERS/ESP32/esp32_p4}"
SRC="$SRC_REPO/wifi_p4_module"
DST="$REPO/esp/p4hosted"
REC="$DST/IMPORT_DIFF.txt"
BASE="$DST/IMPORT_BASELINE.txt"

#  ---- 出典の sha256（取込み時に実測した値。P4 repo HEAD b298550） ----
#       上流ヘッダ（無改変で取り込む＝契約の正本）
UP_FILES=(
	"esp_hosted_core/host/esp_hosted_os_abstraction.h|upstream/esp_hosted_os_abstraction.h|9a604c4f775d108fa7019f03304b46f96a3ebd5147da50e7054b6171ce939d20"
	"esp_hosted_core/common/esp_hosted_header.h|upstream/esp_hosted_header.h|0b1c053e0f1f1008fc94b5558fd85a2bc7c0f6b44a8eebe81a78a035f6a36cfe"
	"esp_hosted_core/common/esp_hosted_interface.h|upstream/esp_hosted_interface.h|e310b9c7b1cda5153c1f5f89acbe238bbf8434bf94dfcdfa18aed5770f8039b9"
	"esp_hosted_core/common/transport/esp_hosted_transport.h|upstream/esp_hosted_transport.h|48655157edf508955a7fa7b5941731f4f2a3863a1510da22485b1a937e07b95c"
	"esp_hosted_core/common/transport/esp_hosted_transport_init.h|upstream/esp_hosted_transport_init.h|137dbd3eb3b6446bdf5b1f840b2389de106805b30b6e3fad80b696c3800de010"
	"esp_hosted_core/host/drivers/transport/sdio/sdio_reg.h|upstream/sdio_reg.h|0a5f1359839a6d14d77ebcb57bffa5d0c20846c122424483264a593b7f5d2395"
)
#       適合層（改名 D-1 ＋ 改変 D-2..D-8 を入れて取り込む）
AD_FILES=(
	"os_adapter/fmp3_hosted_osi.h|p4hosted_osi.h|483eec22cea3fc6cb6ad87eb37a17e4854f4ffc59a05e2b25d7888d7c1f08392"
	"os_adapter/fmp3_hosted_osi.c|p4hosted_osi.c|633767b56f987d268c5c6aec168d9811599ef8422bae792fcf39285ec34b63af"
	"os_adapter/fmp3_hosted_pools.c|p4hosted_pools.c|a0bcc7f243096a404b3b1edde9e7b758f91cb58127913c91318ae2ce7e7e5869"
	"os_adapter/fmp3_hosted_osi.cfg|p4hosted.cfg|04c0ea293038c8317e42efb75bfae39a64ce90b00763de3fa01fb942edaec04d"
)

sha_of() { sha256sum "$1" | cut -d' ' -f1; }

#  基準に載せる取込み物（repo ルート相対）を配列から機械的に組み立てる
#  ——名前の写しを持たない（写しは腐る）。
BASE_FILES=()
for e in "${UP_FILES[@]}" "${AD_FILES[@]}"; do
	rest="${e#*|}"
	BASE_FILES+=("esp/p4hosted/${rest%%|*}")
done
BASE_FILES+=("esp/p4hosted/IMPORT_DIFF.txt")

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

	#  ---- (1') 上流無改変の repo 内証明（出典が無くても言える） ----
	#  取込み先の sha256 が「記録した出典 sha256」と一致すること
	#  ＝「上流ヘッダを 1 バイトも変えずに取り込んだ」の repo 内での言明。
	ng=0
	for e in "${UP_FILES[@]}"; do
		rest="${e#*|}"; d="${rest%%|*}"; want="${rest#*|}"
		if [ ! -f "$DST/$d" ]; then
			echo "$TAG: 不合格——取込み先が無い: $DST/$d" >&2
			ng=$((ng + 1)); continue
		fi
		got="$(sha_of "$DST/$d")"
		if [ "$got" != "$want" ]; then
			echo "$TAG: 不合格——上流ヘッダが出典 sha と違う（改変されている）: $d" >&2
			echo "    出典記録 $want" >&2
			echo "    現物     $got" >&2
			ng=$((ng + 1))
		fi
	done
	[ "$ng" -eq 0 ] || exit 1
	base_msg="$base_msg・上流 ${#UP_FILES[@]} 本は出典 sha と一致"
else
	base_msg="基準照合=skip（--record）"
fi

#  ---------------------------------------------------------------------------
#  (2) 出典突合（出典が在れば実行・無ければ skip）
#  ---------------------------------------------------------------------------
src_missing=0
for e in "${UP_FILES[@]}" "${AD_FILES[@]}"; do
	s="${e%%|*}"
	[ -f "$SRC/$s" ] || { src_missing=1; break; }
done

if [ "$src_missing" -ne 0 ]; then
	if [ "${1:-}" = "--record" ]; then
		echo "$TAG: --record には出典が要る（無い: $SRC）" >&2
		exit 2
	fi
	echo "$TAG: $base_msg / 出典突合=skip（出典がこの機械に無い: $SRC_REPO）"
	echo "  （A1_P4_SRC_REPO でパスを指定できる。基準照合は実施済み。）"
	exit 0
fi

#  ---- ゲート 2: 出典の sha256 が記録どおりか ----
rc=0
for e in "${UP_FILES[@]}" "${AD_FILES[@]}"; do
	s="${e%%|*}"; rest="${e#*|}"; want="${rest#*|}"
	got="$(sha_of "$SRC/$s")"
	if [ "$got" != "$want" ]; then
		echo "$TAG: 不合格——出典が動いている: $s" >&2
		echo "  記録 $want" >&2
		echo "  実測 $got" >&2
		rc=1
	fi
done
[ "$rc" -ne 0 ] && exit 1

#  ---- ゲート 3: 上流ヘッダは 1 バイトも変えていないこと ----
for e in "${UP_FILES[@]}"; do
	s="${e%%|*}"; rest="${e#*|}"; d="${rest%%|*}"
	if [ ! -f "$DST/$d" ]; then
		echo "$TAG: 不合格——取込み先が無い: $DST/$d" >&2
		exit 1
	fi
	if [ "$(sha_of "$SRC/$s")" != "$(sha_of "$DST/$d")" ]; then
		echo "$TAG: 不合格——上流ヘッダが改変されている: $d" >&2
		echo "  上流ヘッダは**契約の正本**であり、改変を許さない。" >&2
		diff -u "$SRC/$s" "$DST/$d" | head -40 >&2
		exit 1
	fi
done

#  ---- ゲート 4: 適合層の正規化差分が記録と一致するか ----
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

src_list=(); dst_list=()
for e in "${AD_FILES[@]}"; do
	s="${e%%|*}"; rest="${e#*|}"; d="${rest%%|*}"
	if [ ! -f "$DST/$d" ]; then
		echo "$TAG: 不合格——取込み先が無い: $DST/$d" >&2
		exit 1
	fi
	src_list+=("$SRC/$s"); dst_list+=("$DST/$d")
done

python3 "$REPO/cmake/a1_p4_hosted_normalize.py" "${src_list[@]}" > "$tmp/src.txt" || exit 1
python3 "$REPO/cmake/a1_p4_hosted_normalize.py" "${dst_list[@]}" > "$tmp/dst.txt" || exit 1

#  diff は差があると 1 を返す。**差があるのが正常**なので終了コードは見ない。
diff -u "$tmp/src.txt" "$tmp/dst.txt" > "$tmp/diff.txt"
#  ヘッダ行（一時パス）は毎回変わるので落とす
grep -v -E '^(---|\+\+\+) ' "$tmp/diff.txt" > "$tmp/diff_nohdr.txt"

#  **`--record` を先に処理する**（7a の鶏と卵を避ける）
if [ "${1:-}" = "--record" ]; then
	cp "$tmp/diff_nohdr.txt" "$REC"
	echo "$TAG: 記録した: $REC ($(wc -l < "$REC") 行)"
	echo "  ※ 差分を録り直したら **--record-baseline も走らせること**（基準が古くなる）。"
	exit 0
fi

if [ ! -f "$REC" ]; then
	echo "$TAG: 不合格——記録が無い: $REC" >&2
	echo "  （--record で作る）" >&2
	exit 1
fi

if ! cmp -s "$tmp/diff_nohdr.txt" "$REC"; then
	echo "$TAG: 不合格——正規化差分が記録と違う" >&2
	diff -u "$REC" "$tmp/diff_nohdr.txt" | head -60 >&2
	exit 1
fi

echo "$TAG: $base_msg / 出典突合=合格（上流 ${#UP_FILES[@]} 本はバイト一致・適合層 ${#AD_FILES[@]} 本は差分 $(wc -l < "$REC") 行が記録どおり）"
exit 0
