#!/bin/bash
#
#  ESP32-P4 統合 段1: chip 層の複製が fmp3_core pristine から乖離していないか
#  （2026-08-14。統合計画 判断点 B-2 の担保）
#
#  使い方: a1_p4_chip_pristine_audit.sh <REPO_CHIPDIR> <CORE_CHIPDIR> <ADDED_LIST>
#    REPO_CHIPDIR … 本 repo 側の複製     fmp3/arch/riscv_gcc/esp32p4
#    CORE_CHIPDIR … fmp3_core 側 pristine fmp3/fmp3_core/arch/riscv_gcc/esp32p4
#    ADDED_LIST   … repo 側にだけ在ってよいファイル名（カンマ区切り。監査対象外）
#
#  終了コード: 0=一致 / 1=乖離あり / 2以上=監査そのものの失敗
#
#  ------------------------------------------------------------------
#  なぜこの監査が要るのか
#  ------------------------------------------------------------------
#  判断点 B-2 は「chip 依存部を本 repo へ複製して本 repo が管理する」と
#  決めたが、その代償として **同じものがツリーに 2 部ある** 状態になる
#  （fmp3_core submodule 側と本 repo 側）。片方だけ直すと、
#    - ビルドは通る（消費側は repo 側しか見ない）
#    - 上流追従（fmp3_core の pin 更新）で乖離が黙って埋もれる
#  という壊れ方をする。**エラーにならない乖離**なので、明示的に測るしかない。
#
#  ------------------------------------------------------------------
#  本監査の限界（先に書く）
#  ------------------------------------------------------------------
#  (a) 測るのは「本 repo の複製 == 現在の fmp3_core pin」までである。
#      fmp3_core pin と svn live（TOPPERS の本家）の一致は測らない
#      （それは fmp3_core 側 tools/import_upstream.sh の担当）。
#  (b) ADDED_LIST に載せたファイルは検査しない。ここを安易に増やすと
#      監査は「何も見ていない」状態へ静かに近づく。増やすときは
#      「なぜ上流に無いのか」を README に書くこと。
#  (c) 逆方向（pristine にあって repo に無い）は**欠落として検出する**。
#      上流がファイルを増やしたのに複製が追いつかない場合がこれに当たる。
#
#  ------------------------------------------------------------------
#  申告つきの意図的な乖離（2026-08-16 追加）
#  ------------------------------------------------------------------
#  chip 層にも「上流の欠陥を本 repo で先に直す」という要求が出た（D1: CLIC の
#  INT_IPM の下位5ビット1詰め）。それまで本監査は**バイト同一しか許さず、
#  申告の口が無かった**ので、直すには監査を外すしかない＝監査が「邪魔だから
#  切る物」になってしまう。そこで target 層（a1_p4_target_import_audit.sh +
#  IMPORT_PROVENANCE.md §2）と**同じ作法**の申告経路を入れる。
#
#  申告の正本は <REPO_CHIPDIR>/IMPORT_PROVENANCE.md の §2 の表で、1 行につき
#  **2 つの sha256** を持つ:
#     乖離前 sha256 … fmp3_core 側の現物と一致すること
#     乖離後 sha256 … 複製側の現物と一致すること
#  両方を要求するのが肝である。乖離後だけを見ると、**上流 pin が同じ場所を
#  直したときに黙って素通り**する（複製が古いまま「申告どおり」になる）。
#  乖離前も見るので、その場合は止まって人間の判断を要求する。
#
#  IMPORT_PROVENANCE.md そのものは pristine に無いファイルなので、
#  ADDED_LIST に載せずとも**常に対象外**とする（表が自分自身を申告する
#  という循環を作らない）。
#
set -u

REPO_DIR="${1:?usage: a1_p4_chip_pristine_audit.sh <REPO_CHIPDIR> <CORE_CHIPDIR> <ADDED_LIST>}"
CORE_DIR="${2:?}"
ADDED_CSV="${3-}"

for d in "$REPO_DIR" "$CORE_DIR"; do
    if [ ! -d "$d" ]; then
        echo "[p4-pristine-audit] 監査失敗: ディレクトリが無い: $d" >&2
        exit 2
    fi
done

#  repo 側にだけ在ってよいファイル（新規に書いたもの）
ADDED=""
if [ -n "${ADDED_CSV}" ]; then
    ADDED="$(printf '%s' "${ADDED_CSV}" | tr ',' '\n')"
fi
is_added() {
    [ -n "${ADDED}" ] || return 1
    printf '%s\n' "${ADDED}" | grep -qxF "$1"
}

#
#  申告表（§2 の意図的な乖離）を読む。無ければ「申告ゼロ」として続ける
#  ——表が無いこと自体は不正ではない（乖離が 1 件も無ければ表は要らない）。
#  ただし**表が在るのに読めない**（書式が変わった等）ときは、素通りさせず止める。
#
DOC="${REPO_DIR}/IMPORT_PROVENANCE.md"
declare -A DECL_BEFORE=()
declare -A DECL_AFTER=()
DECL_N=0
if [ -f "${DOC}" ]; then
    #  行の形: | `name` | `<64hex>` | `<64hex>` | 説明 |
    #  awk で列に割ってから判定する（正規表現 1 本で分類すると後戻りで誤る）。
    while read -r name before after; do
        DECL_BEFORE[$name]="$before"
        DECL_AFTER[$name]="$after"
        DECL_N=$((DECL_N + 1))
    done < <(awk '
        /^\|/ {
            n = split($0, c, "|");
            m = 0; delete f;
            for (i = 2; i < n; i++) { s = c[i]; gsub(/^[ \t]+|[ \t]+$/, "", s); f[++m] = s; }
            if (m < 3) next;
            if (f[1] !~ /^`[^`]+`$/) next;
            if (f[2] !~ /^`[0-9a-f]{64}`$/) next;
            if (f[3] !~ /^`[0-9a-f]{64}`$/) next;
            printf "%s %s %s\n", substr(f[1], 2, length(f[1]) - 2), \
                                 substr(f[2], 2, 64), substr(f[3], 2, 64);
        }' "${DOC}")
fi

#  対象が 0 件のまま 0 を返さない（always-pass を作らない）
CHECKED=0
DIFFS=0
MISSING=0
EXTRA=0
DECL_OK=0

sha_of() { sha256sum "$1" | cut -d' ' -f1; }

#  1) pristine の全ファイルが repo 側にバイト同一で在るか
#     （同一でなければ §2 の申告と照合する）
while IFS= read -r rel; do
    if [ ! -f "${REPO_DIR}/${rel}" ]; then
        echo "[p4-pristine-audit] 欠落: ${rel}（fmp3_core にあって複製に無い）" >&2
        MISSING=$((MISSING + 1))
        continue
    fi
    CHECKED=$((CHECKED + 1))
    if cmp -s "${CORE_DIR}/${rel}" "${REPO_DIR}/${rel}"; then
        continue
    fi

    #  ---- ここから先は「バイト同一でない」ファイルだけ ----
    exp_before="${DECL_BEFORE[$rel]:-}"
    exp_after="${DECL_AFTER[$rel]:-}"
    if [ -z "${exp_before}" ]; then
        echo "[p4-pristine-audit] 乖離: ${rel}（IMPORT_PROVENANCE.md §2 に申告が無い）" >&2
        DIFFS=$((DIFFS + 1))
        continue
    fi
    got_before="$(sha_of "${CORE_DIR}/${rel}")"
    got_after="$(sha_of "${REPO_DIR}/${rel}")"
    ng=0
    if [ "${got_before}" != "${exp_before}" ]; then
        echo "[p4-pristine-audit] 申告と不一致(乖離前): ${rel}" >&2
        echo "[p4-pristine-audit]   表   ${exp_before}" >&2
        echo "[p4-pristine-audit]   現物 ${got_before}（fmp3_core 側）" >&2
        echo "[p4-pristine-audit]   → 上流 pin が同じファイルを変えた可能性がある。" >&2
        echo "[p4-pristine-audit]      複製へ取り込み直し、表の 2 つの sha を更新すること。" >&2
        ng=1
    fi
    if [ "${got_after}" != "${exp_after}" ]; then
        echo "[p4-pristine-audit] 申告と不一致(乖離後): ${rel}" >&2
        echo "[p4-pristine-audit]   表   ${exp_after}" >&2
        echo "[p4-pristine-audit]   現物 ${got_after}（複製側）" >&2
        echo "[p4-pristine-audit]   → 申告した以上の改変がある。表を更新するか、改変を戻すこと。" >&2
        ng=1
    fi
    if [ "${ng}" -ne 0 ]; then
        DIFFS=$((DIFFS + 1))
    else
        DECL_OK=$((DECL_OK + 1))
    fi
done < <(cd "${CORE_DIR}" && find . -type f -printf '%P\n' | sort)

#  2) repo 側にだけ在るファイルは、明示リストに載っているものだけを許す
while IFS= read -r rel; do
    [ -f "${CORE_DIR}/${rel}" ] && continue
    #  申告表そのものは常に対象外（表が自分を申告する循環を作らない）
    [ "${rel}" = "IMPORT_PROVENANCE.md" ] && continue
    if is_added "${rel}"; then
        continue
    fi
    echo "[p4-pristine-audit] 未申告の追加ファイル: ${rel}" >&2
    echo "[p4-pristine-audit]   （意図した追加なら CMakeLists の ADDED リストへ載せ、理由を記録すること）" >&2
    EXTRA=$((EXTRA + 1))
done < <(cd "${REPO_DIR}" && find . -type f -printf '%P\n' | sort)

if [ "${CHECKED}" -eq 0 ]; then
    echo "[p4-pristine-audit] 監査失敗: 比較対象が 0 件。パスの指定を疑うこと" >&2
    exit 2
fi

if [ $((DIFFS + MISSING + EXTRA)) -ne 0 ]; then
    echo "[p4-pristine-audit] NG: 乖離=${DIFFS} 欠落=${MISSING} 未申告追加=${EXTRA}（比較 ${CHECKED} 件）" >&2
    echo "[p4-pristine-audit] 判断点 B-2 の前提（複製は fmp3_core pin とバイト同一）が崩れている。" >&2
    exit 1
fi

echo "[p4-pristine-audit] OK: ${CHECKED} 件を検査（うち申告済み乖離 ${DECL_OK} 件 / 表の申告 ${DECL_N} 件、repo 側追加 $(printf '%s\n' "${ADDED}" | grep -c . || true) 件は対象外）"
exit 0
