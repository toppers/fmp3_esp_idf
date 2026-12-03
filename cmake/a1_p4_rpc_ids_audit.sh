#!/bin/bash
#
#  段 7c / 判断点 C 第 2 段（2026-08-16）: RPC ID 生成物の**取込み監査**
#  ============================================================================
#
#  何をするか
#    `esp/p4hosted/generated/hosted_rpc_ids.h` は、esp-hosted の protobuf 生成コード
#    から `cmake/a1_p4_rpc_proto_extract.py` が**機械抽出**した生成物である
#    （手で書き写さない。理由は抽出器の冒頭コメント）。
#    本台本は「その生成物が抽出元と食い違っていないか」を configure のたびに測る。
#
#  ============================================================================
#  なぜ出典 repo を読まなくなったか（判断点 C 第 2 段）
#  ============================================================================
#  旧配線（`cmake/a1_p4_stage1.cmake` の R2-i）は抽出元を**出典 repo**
#  （`~/TOPPERS/ESP32/esp32_p4/wifi_p4_module/esp_hosted_core/common/proto/`）
#  から直接読んでいた。出典が無い機械では rc=2（検査不能）＝**検査が消えていた**。
#
#  抽出元の 2 本は**本 repo へバイト同一で取り込んだ**
#  （`esp/p4hosted/upstream/proto/`。provenance は同ディレクトリの
#   `IMPORT_PROVENANCE.md`）。**生成物の sha を基準にする案より、抽出元を取り込む
#   案を採った**——前者だと「抽出器が壊れていないこと」が二度と測れなくなるからで、
#  それは positive control（`a1_p4_rpc_proto_selftest.sh`）の土台でもある。
#  取込み量は 1.6 MB（.c 1108490 B ＋ .h 510097 B）で、repo の pack（22 MiB）に対して
#  許容できると判断した。
#
#  検査は 2 段構え:
#    (1) **基準照合**（常に実行・これが正）
#        (1a) 取り込んだ抽出元 2 本が `IMPORT_BASELINE.txt` の sha256 どおりか
#        (1b) その抽出元から**実際に抽出し直して**、コミット済み生成物と一致するか
#             ⇒ 生成物の sha を持つより強い（抽出器の挙動まで測る）
#    (2) **出典突合**（出典が在れば実行・無ければ skip）
#        取り込んだ 2 本が出典 repo の現物と 1 バイトも違わないか
#
#  **skip を黙って合格に読み替えない。** 出力に「基準照合=…／出典突合=…」を必ず出す。
#
#  終了コード
#    0 … 合格（基準照合が合格。出典突合は合格または skip）
#    1 … 不合格
#    2 … **監査そのものが実行不能**（基準ファイルが無い・壊れている）。合格ではない。
#
#  使い方
#    bash cmake/a1_p4_rpc_ids_audit.sh                    … 監査
#    bash cmake/a1_p4_rpc_ids_audit.sh --record-baseline  … repo 内基準を録り直す
#
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
. "$REPO/cmake/a1_p4_import_baseline.sh"

TAG="a1_p4_rpc_ids_audit"
SRC_REPO="${A1_P4_SRC_REPO:-$HOME/TOPPERS/ESP32/esp32_p4}"
SRC_DIR="$SRC_REPO/wifi_p4_module/esp_hosted_core/common/proto"
PROTO_DIR="$REPO/esp/p4hosted/upstream/proto"
PBC="$PROTO_DIR/esp_hosted_rpc.pb-c.c"
PBH="$PROTO_DIR/esp_hosted_rpc.pb-c.h"
GEN="$REPO/esp/p4hosted/generated/hosted_rpc_ids.h"
BASE="$PROTO_DIR/IMPORT_BASELINE.txt"

BASE_FILES=(
	"esp/p4hosted/upstream/proto/esp_hosted_rpc.pb-c.c"
	"esp/p4hosted/upstream/proto/esp_hosted_rpc.pb-c.h"
)

if [ "${1:-}" = "--record-baseline" ]; then
	baseline_record "$BASE" "$REPO" "${BASE_FILES[@]}"
	exit $?
fi

#  ---------------------------------------------------------------------------
#  (1a) 抽出元が基準どおりか
#  ---------------------------------------------------------------------------
baseline_verify "$BASE" "$REPO" "$TAG"
rc=$?
[ "$rc" -eq 0 ] || exit "$rc"
base_n="$BASELINE_N"

#  ---------------------------------------------------------------------------
#  (1b) 抽出し直して、コミット済み生成物と一致するか
#  ---------------------------------------------------------------------------
out="$(python3 "$REPO/cmake/a1_p4_rpc_proto_extract.py" \
	--pbc "$PBC" --pbh "$PBH" --contract "$GEN" 2>&1)"
rc=$?
if [ "$rc" -ne 0 ]; then
	#  抽出元は (1a) で在ることを確かめた後なので、ここでの 2 は
	#  「生成物が無い」等の**本当の異常**である。0 に読み替えない。
	echo "$TAG: 不合格——抽出照合が通らない（rc=$rc）" >&2
	echo "$out" >&2
	[ "$rc" -eq 2 ] && exit 2
	exit 1
fi
extract_msg="$(printf '%s' "$out" | tr -d '\n')"

#  ---------------------------------------------------------------------------
#  (2) 出典突合（出典が在れば実行・無ければ skip）
#  ---------------------------------------------------------------------------
if [ ! -f "$SRC_DIR/esp_hosted_rpc.pb-c.c" ] || [ ! -f "$SRC_DIR/esp_hosted_rpc.pb-c.h" ]; then
	echo "$TAG: 基準照合=合格（抽出元 ${base_n} 本・${extract_msg}） / 出典突合=skip（出典がこの機械に無い: $SRC_REPO）"
	exit 0
fi

for f in esp_hosted_rpc.pb-c.c esp_hosted_rpc.pb-c.h; do
	if ! cmp -s "$SRC_DIR/$f" "$PROTO_DIR/$f"; then
		echo "$TAG: 不合格——取り込んだ抽出元が出典と違う: $f" >&2
		echo "  出典 $SRC_DIR/$f" >&2
		echo "  複製 $PROTO_DIR/$f" >&2
		echo "  出典が動いたなら取り込み直し、--record-baseline を走らせること。" >&2
		exit 1
	fi
done

echo "$TAG: 基準照合=合格（抽出元 ${base_n} 本・${extract_msg}） / 出典突合=合格（抽出元 2 本が出典とバイト同一）"
exit 0
