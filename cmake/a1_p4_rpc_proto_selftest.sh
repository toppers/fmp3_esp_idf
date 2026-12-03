#!/usr/bin/env bash
#
#  段 7c — RPC ID 抽出器が**実ズレを検知する**ことの実演（positive control）
#
#  判定基準: 非公開作業記録/20260816-p4-7c-rpc-wifi/AC.md §3-2
#
#  ============================================================================
#  なぜ要るか
#  ============================================================================
#  「無改変で rc=0」は、検査器が**何も見ていなくても**得られる。
#  ⇒ **ずらしたら落ちること**を実演しないと、抽出器が生きている証拠にならない
#     （壊れた検証は成功と同じ顔をする＝positive control が要る）。
#
#  抽出元は**読み取り専用の資材**として扱い、写しを作ってそちらを壊す。
#  抽出元そのものには 1 バイトも触れない。
#
#  ============================================================================
#  2026-08-16（判断点 C 第 2 段）: 抽出元を**本 repo 内の取込み物**へ切り替えた
#  ============================================================================
#  旧版は出典 repo（`~/TOPPERS/ESP32/esp32_p4`）を読んでいたので、出典が無い機械では
#  `exit 2`（検査不能）になり、**positive control そのものが実演できなかった**。
#  抽出元 2 本は `esp/p4hosted/upstream/proto/` へバイト同一で取り込んである
#  （provenance は同ディレクトリの `IMPORT_PROVENANCE.md`、基準は `IMPORT_BASELINE.txt`）。
#  ⇒ **どの機械でも 9 件の positive control を実演できる。**
#  取り込んだ写しが出典と一致していることの継続確認は
#  `cmake/a1_p4_rpc_ids_audit.sh` の「出典突合」が受け持つ（役割の分離）。
#
#  終了コード: 0 = 全 positive control が期待どおり / 1 = 期待から外れたものがある
#              2 = 抽出元がこの repo に無い（**監査が実行不能**。合格ではない）
#
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PROTO_DIR="$REPO/esp/p4hosted/upstream/proto"
PBC="$PROTO_DIR/esp_hosted_rpc.pb-c.c"
PBH="$PROTO_DIR/esp_hosted_rpc.pb-c.h"
GEN="$REPO/esp/p4hosted/generated/hosted_rpc_ids.h"
EXTRACT="$REPO/cmake/a1_p4_rpc_proto_extract.py"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

n_pass=0
n_fail=0

#  期待した終了コードが出たか。**出力も残す**（「落ちた」だけでは直せない）。
expect() {
	local name="$1" want="$2"; shift 2
	local out rc
	out="$("$@" 2>&1)"
	rc=$?
	if [ "$rc" = "$want" ]; then
		echo "  PC $name: rc=$rc（期待どおり）"
		n_pass=$((n_pass + 1))
	else
		echo "  PC $name: rc=$rc **期待 $want と違う**"
		echo "$out" | sed 's/^/      /' | head -8
		n_fail=$((n_fail + 1))
	fi
}

echo "a1_p4_rpc_proto_selftest: 抽出元（repo 内取込み物） $PROTO_DIR"

if [ ! -f "$PBC" ] || [ ! -f "$PBH" ]; then
	echo "  **監査が実行不能**: 抽出元が repo に無い（$PBC）"
	echo "  ⇒ positive control を実演できない。**合格に読み替えない。**"
	exit 2
fi

#  ---- PC-a: 無改変で照合が通る ----
expect "a(無改変)" 0 python3 "$EXTRACT" --pbc "$PBC" --pbh "$PBH" --contract "$GEN"

#  出典の写しを作る（**出典は読むだけ**）
cp "$PBC" "$TMP/pbc.c"
cp "$PBH" "$TMP/pbh.h"
cp "$GEN" "$TMP/gen.h"

#  ---- PC-b: RpcId の値を 1 つずらす（列挙の側） ----
#  Req_GetCoprocessorFwVersion = 350 -> 351。payload field 番号は 350 のままなので、
#  生成物が変わる（＝陳腐化として落ちる）。
sed 's/RPC_ID__Req_GetCoprocessorFwVersion = 350/RPC_ID__Req_GetCoprocessorFwVersion = 351/' \
	"$TMP/pbh.h" > "$TMP/pbh_b.h"
if cmp -s "$TMP/pbh.h" "$TMP/pbh_b.h"; then
	echo "  PC b: **仕込みが効いていない**（sed が一致しなかった）"
	n_fail=$((n_fail + 1))
else
	expect "b(RpcId をずらす)" 1 \
		python3 "$EXTRACT" --pbc "$TMP/pbc.c" --pbh "$TMP/pbh_b.h" --contract "$GEN"
fi

#  ---- PC-c: field descriptor の番号を 1 つずらす（descriptor の側） ----
#  envelope の "uid", 3 -> "uid", 4。
awk '
	/^    "uid",$/ { print; getline; if ($0 == "    3,") { print "    4,"; next } }
	{ print }
' "$TMP/pbc.c" > "$TMP/pbc_c.c"
if cmp -s "$TMP/pbc.c" "$TMP/pbc_c.c"; then
	echo "  PC c: **仕込みが効いていない**（awk が一致しなかった）"
	n_fail=$((n_fail + 1))
else
	expect "c(field 番号をずらす)" 1 \
		python3 "$EXTRACT" --pbc "$TMP/pbc_c.c" --pbh "$TMP/pbh.h" --contract "$GEN"
fi

#  ---- PC-c2: **不変条件（payload field == msg_id）が壊れたら落ちる** ----
#  payload の req_get_coprocessor_fwversion を 350 -> 351 にする。
#  生成物は変わる（＝陳腐化で落ちる）が、それに加えて
#  **仮に生成物を作り直しても `_Static_assert` がコンパイルで落ちる**——
#  そちらは §3-2 の R2-i がコンパイルで見る。ここでは抽出側の検知を見る。
awk '
	/^    "req_get_coprocessor_fwversion",$/ { print; getline; if ($0 == "    350,") { print "    351,"; next } }
	{ print }
' "$TMP/pbc.c" > "$TMP/pbc_c2.c"
if cmp -s "$TMP/pbc.c" "$TMP/pbc_c2.c"; then
	echo "  PC c2: **仕込みが効いていない**（awk が一致しなかった）"
	n_fail=$((n_fail + 1))
else
	expect "c2(payload field をずらす)" 1 \
		python3 "$EXTRACT" --pbc "$TMP/pbc_c2.c" --pbh "$TMP/pbh.h" --contract "$GEN"
	#  そのうえで、**生成し直すと `_Static_assert` を含むヘッダが出る**ことを見る
	python3 "$EXTRACT" --pbc "$TMP/pbc_c2.c" --pbh "$TMP/pbh.h" \
		--contract "$TMP/c2_out.h" --write >/dev/null 2>&1
	if grep -q '^#define HOSTED_RPC_PAYLOAD_REQ_GET_COPROC_FWVER *351' "$TMP/c2_out.h" 2>/dev/null; then
		echo "  PC c2b: 生成物に 351 が入り、_Static_assert が 350 と食い違う（コンパイルで落ちる形）"
		n_pass=$((n_pass + 1))
	else
		echo "  PC c2b: **生成物にずれが現れない**"
		n_fail=$((n_fail + 1))
	fi
fi

#  ---- PC-d: 生成物の陳腐化（生成物側を 1 行変える） ----
sed 's/#define HOSTED_RPC_TYPE_REQ        1/#define HOSTED_RPC_TYPE_REQ        9/' \
	"$TMP/gen.h" > "$TMP/gen_d.h"
if cmp -s "$TMP/gen.h" "$TMP/gen_d.h"; then
	echo "  PC d: **仕込みが効いていない**"
	n_fail=$((n_fail + 1))
else
	expect "d(生成物の陳腐化)" 1 \
		python3 "$EXTRACT" --pbc "$PBC" --pbh "$PBH" --contract "$TMP/gen_d.h"
fi

#  ---- PC-e: 抽出元が無い＝**検査不能（2）**。0 に読み替えない ----
expect "e(抽出元が無い)" 2 \
	python3 "$EXTRACT" --pbc "$TMP/no_such.c" --pbh "$PBH" --contract "$GEN"

#  ---- PC-f: 生成物が無い＝**不合格（1）**。「無いから通った」を作らない ----
expect "f(生成物が無い)" 1 \
	python3 "$EXTRACT" --pbc "$PBC" --pbh "$PBH" --contract "$TMP/no_such.h"

#  ---- PC-g: 戻すと再び通る ----
expect "g(戻すと通る)" 0 python3 "$EXTRACT" --pbc "$PBC" --pbh "$PBH" --contract "$GEN"

echo "a1_p4_rpc_proto_selftest: pass=$n_pass fail=$n_fail"
[ "$n_fail" = 0 ] || exit 1
exit 0
