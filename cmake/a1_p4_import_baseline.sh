#!/bin/bash
#
#  取込み監査の「repo 内基準」共通部（2026-08-16・判断点 C 第 2 段）
#  ============================================================================
#
#  なぜ要るのか
#  ----------------------------------------------------------------------------
#  段 7a/7b/7c の取込み監査は、出典 repo（`~/TOPPERS/ESP32/esp32_p4`、参照専用で
#  凍結中）を**実際に読んで**突き合わせていた。これは出典が在るこの機械では
#  一番強い検査だが、**出典が無い機械では検査そのものが消える**。
#
#  同じ問題を先に踏んで解いた台本が本 repo に 5 本ある
#  （`a1_p4_chip_pristine_audit.sh` / `a1_p4_tools_import_audit.sh` /
#   `a1_p4_target_import_audit.sh` / `a1_p4_intno_audit.sh` /
#   `a1_p4_intr_source_audit.sh`）。`a1_p4_tools_import_audit.sh:10-14` が理由を
#  明記している——**機械ローカルの資源を検査の前提にすると、他機で「対象なし＝成功」
#  に化ける（always-pass）**。
#
#  よって取込み監査を 2 段構えにする:
#    (1) **基準照合**（常に実行・これが正）… repo 内に固定した sha256 基準と現物
#    (2) **出典突合**（在れば実行）      … 従来どおり出典 repo と突き合わせる
#  そして **(2) を飛ばしたことを黙って合格に読み替えない**——出力に
#  `基準照合=合格 / 出典突合=skip` と両方を明示する。
#
#  基準ファイルの書式
#  ----------------------------------------------------------------------------
#      #  で始まる行はコメント。空行は無視。
#      <sha256>  <repo ルートからの相対パス>
#  （`sha256sum` の出力そのままの形。人間が `sha256sum -c` でも確かめられる。）
#
#  使い方（source して使う）
#      . "$(dirname "$0")/a1_p4_import_baseline.sh"
#      baseline_verify "<基準ファイル>" "<repo ルート>" "<台本名>"   # 0/1/2
#      baseline_record "<基準ファイル>" "<repo ルート>" <相対パス...>
#
#  返り値（`baseline_verify`）
#      0 … 全件一致
#      1 … 不一致・欠落あり（**不合格**）
#      2 … 基準そのものが読めない（**監査が実行不能**。合格ではない）
#
set -u

#  基準ファイルを読んで現物と突き合わせる。
#  BASELINE_N に検査件数を残す（呼出し側がメッセージに使う）。
BASELINE_N=0
baseline_verify() {
	local mf="$1" root="$2" tag="$3"
	local sha rel got n=0 ng=0

	BASELINE_N=0
	if [ ! -f "$mf" ]; then
		echo "$tag: **監査が実行不能**——基準ファイルが無い: $mf" >&2
		echo "  （--record-baseline で作る。合格ではない。）" >&2
		return 2
	fi

	while read -r sha rel; do
		case "$sha" in ''|'#'*) continue ;; esac
		[ -n "${rel:-}" ] || continue
		case "$sha" in
			*[!0-9a-f]* | "" )
				echo "$tag: **監査が実行不能**——基準の書式が壊れている: '$sha  $rel'" >&2
				return 2 ;;
		esac
		if [ "${#sha}" -ne 64 ]; then
			echo "$tag: **監査が実行不能**——基準の sha256 が 64 桁でない: '$sha  $rel'" >&2
			return 2
		fi
		n=$((n + 1))
		if [ ! -f "$root/$rel" ]; then
			echo "$tag: 不合格——基準に在るファイルが現物に無い: $rel" >&2
			ng=$((ng + 1))
			continue
		fi
		got="$(sha256sum "$root/$rel")"; got="${got%% *}"
		if [ "$got" != "$sha" ]; then
			echo "$tag: 不合格——取込み物が基準から動いている: $rel" >&2
			echo "    基準 $sha" >&2
			echo "    現物 $got" >&2
			ng=$((ng + 1))
		fi
	done < "$mf"

	#  **対象 0 件で 0 を返さない**（always-pass を作らない）
	if [ "$n" -eq 0 ]; then
		echo "$tag: **監査が実行不能**——基準に 1 件も載っていない: $mf" >&2
		return 2
	fi

	BASELINE_N="$n"
	[ "$ng" -eq 0 ] || return 1
	return 0
}

#  基準を採り直す。**出典 repo が在るうちに 1 度だけ**行う操作であり、
#  日常の監査では呼ばない（呼ぶと「現物に合わせて基準が動く」＝検査が消える）。
baseline_record() {
	local mf="$1" root="$2"; shift 2
	local rel tmp
	tmp="$(mktemp)"
	{
		echo "#  取込み物の repo 内基準（sha256）。自動生成: a1_p4_import_baseline.sh"
		echo "#  **手で編集しない。**採り直しは各監査台本の --record-baseline で行う。"
		echo "#  書式: <sha256>  <repo ルートからの相対パス>"
	} > "$tmp"
	for rel in "$@"; do
		if [ ! -f "$root/$rel" ]; then
			echo "baseline_record: 対象が無い: $root/$rel" >&2
			rm -f "$tmp"
			return 1
		fi
		printf '%s  %s\n' "$(sha256sum "$root/$rel" | cut -d' ' -f1)" "$rel" >> "$tmp"
	done
	mv "$tmp" "$mf"
	echo "baseline_record: 記録した: $mf（$# 件）"
	return 0
}
