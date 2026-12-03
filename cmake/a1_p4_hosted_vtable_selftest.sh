#!/bin/bash
#
#  段7b H1 の **positive control**: 「検査が実際に検査していること」の実演
#
#  なぜ要るか
#  ------------------------------------------------------------------
#  「A と B が一致した」は、比較器が壊れていても得られる
#  （壊れた検証は成功と同じ顔をする＝positive control が要る）。
#  本台本は**わざとずらして落ちること**を実演する。落ちなければ検査器が壊れている。
#
#  とくに PC-4/PC-5 が要点である:
#    - PC-4: **型だけ**を変えると、名前・順序の照合（Python 側）は**素通りする**。
#      落とすのは生成物 (iii) `__builtin_types_compatible_p` の
#      `_Static_assert` ＝ **コンパイル**である。
#    - PC-5: 同じ改変に対し、(ii) `offsetof` だけの契約は **always-pass** になる
#      ——関数ポインタは全部同じ大きさなので位置が動かないため。
#      ⇒ **offsetof だけの検査では足りない**ことの実演。
#
#  出典（A・B）は**読むだけ**。すべて一時ディレクトリの複製に対して行う。
#
#  使い方:  bash cmake/a1_p4_hosted_vtable_selftest.sh [--src-a <A> --src-b <B>]
#  終了コード: 0 = 全 PC が期待どおり / 1 = どれかが期待と違う / 2 = 検査不能
#
set -u

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CHK="$REPO/cmake/a1_p4_hosted_vtable_check.py"
CC="${CC:-gcc}"

SRC_A="${A1_P4_HOSTED_SRC_A:-$REPO/esp/p4hosted/upstream/esp_hosted_os_abstraction.h}"
SRC_B="${A1_P4_HOSTED_SRC_B:-$REPO/esp/p4hosted/p4hosted_osi.h}"
while [ $# -gt 0 ]; do
	case "$1" in
		--src-a) SRC_A="$2"; shift 2;;
		--src-b) SRC_B="$2"; shift 2;;
		*) echo "unknown arg: $1" >&2; exit 2;;
	esac
done

if [ ! -f "$SRC_A" ] || [ ! -f "$SRC_B" ]; then
	echo "a1_p4_hosted_vtable_selftest: 検査不能——ヘッダが無い" >&2
	echo "  A=$SRC_A" >&2
	echo "  B=$SRC_B" >&2
	exit 2
fi

T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/w" "$T/stubA" "$T/stubB"

#  B は <kernel.h>/<t_syslog.h> を引くので、**宣言の抽出に必要な最小限**だけを
#  スタブで供給する（本番ビルドでは実物の include path が渡る）。
printf 'typedef const char *esp_event_base_t;\n' > "$T/stubA/esp_event_base.h"
printf 'typedef long EXINF;\n' > "$T/stubB/kernel.h"
printf '\n' > "$T/stubB/t_syslog.h"

DEFS_A=(-D 'H_TRANSPORT_SPI 1' -D 'H_TRANSPORT_SDIO 2' -D 'H_TRANSPORT_SPI_HD 3'
        -D 'H_TRANSPORT_UART 4' -D 'H_TRANSPORT_IN_USE 2' -D 'H_USE_MEMPOOL 0')

reset_tree() {
	cp "$SRC_A" "$T/w/a.h"
	cp "$SRC_B" "$T/w/b.h"
}

#  Python 側（名前・順序・生成物の陳腐化）
run_py() {   # $1 = emit|verify ; echo rc
	local mode="$1"; shift
	local extra=()
	[ "$mode" = "emit" ] && extra=(--emit)
	python3 "$CHK" --cc "$CC" --quiet \
		--header-a "$T/w/a.h" --header-b "$T/w/b.h" \
		"${DEFS_A[@]}" -I "$T/stubA" --inc-b "$T/stubB" \
		--contract "$T/w/contract.h" "${extra[@]}" >"$T/w/py.log" 2>&1
	echo $?
}

#  コンパイル側（型・位置の `_Static_assert`）
run_cc() {   # $1 = contract file ; echo rc
	cat > "$T/w/use.c" <<-EOF
	#include "b.h"
	#include "$(basename "$1")"
	int a1_dummy = HOSTED_VTABLE_NSLOT;
	EOF
	"$CC" -c -I "$T/stubB" -I "$T/w" -Wall "$T/w/use.c" -o /dev/null \
		>"$T/w/cc.log" 2>&1
	echo $?
}

NG=0
report() {   # $1 = 名前 ; $2 = 期待 ; $3 = 実際 ; $4 = 補足
	if [ "$2" = "$3" ]; then
		printf '  %-46s 期待=%-14s 実際=%-14s PASS  %s\n' "$1" "$2" "$3" "${4:-}"
	else
		printf '  %-46s 期待=%-14s 実際=%-14s **FAIL** %s\n' "$1" "$2" "$3" "${4:-}"
		NG=1
	fi
}

echo "a1_p4_hosted_vtable_selftest: A=$SRC_A"
echo "a1_p4_hosted_vtable_selftest: B=$SRC_B"
echo

#  ---- PC-0: 無改変は通る（これが通らないなら以降は意味を持たない） ----
reset_tree
rc="$(run_py emit)";  report "PC-0a 無改変: 抽出と生成"        "0" "$rc"
NSLOT="$(sed -n 's/^#define HOSTED_VTABLE_NSLOT \([0-9]*\)$/\1/p' "$T/w/contract.h")"
rc="$(run_cc "$T/w/contract.h")"; report "PC-0b 無改変: 契約を B へコンパイル" "0" "$rc" "(スロット数=$NSLOT)"

#  ---- PC-1: H_USE_MEMPOOL の定義有無だけずらす（2026-07-09 の実機クラッシュの再現） ----
reset_tree
sed -i 's|^#define H_USE_MEMPOOL 1|/* selftest: definition removed */|' "$T/w/b.h"
rc="$(run_py verify)"
report "PC-1 H_USE_MEMPOOL の定義有無がずれる" "1" "$rc" \
	"$(sed -n 's/^ *slot \([0-9]*\): .*/落ちたスロット=\1/p' "$T/w/py.log" | head -1)"

#  ---- PC-2: スロットを 1 つ改名 ----
reset_tree
sed -i 's|int (\*_h_restart_host)(void);|int (*_h_restart_host_RENAMED)(void);|' "$T/w/b.h"
rc="$(run_py verify)"; report "PC-2 スロットの改名" "1" "$rc"

#  ---- PC-3: 隣り合うスロットを入れ替える（順序） ----
reset_tree
python3 - "$T/w/b.h" <<'EOF'
import sys, re
p = sys.argv[1]; s = open(p).read()
x = "\tint    (*_h_unlock_mutex)(void * mutex_handle);\n"
y = "\tvoid*  (*_h_create_mutex)(void);\n"
assert x in s and y in s, "selftest: 入替え対象が見つからない"
s = s.replace(x + y, y + x)
open(p, "w").write(s)
EOF
rc="$(run_py verify)"; report "PC-3 スロットの並べ替え" "1" "$rc"

#  ---- PC-4: 型だけを変える（名前も順序も同じ） ----
reset_tree
sed -i 's|int (\*_h_sdio_read_block)(void \*ctx, uint32_t reg, uint8_t \*data, uint16_t size, bool lock_required);|int (*_h_sdio_read_block)(void *ctx, uint32_t reg, uint8_t *data, uint32_t size, bool lock_required);|' "$T/w/b.h"
if ! grep -q 'uint8_t \*data, uint32_t size' "$T/w/b.h"; then
	echo "  PC-4 の改変が当たっていない（sed のパターンが古い） **FAIL**"; NG=1
fi
rc="$(run_py verify)"
report "PC-4a 型だけの改変: Python は**素通りする**" "0" "$rc" "(名前・順序は同じなので当然)"
rc="$(run_cc "$T/w/contract.h")"
report "PC-4b 型だけの改変: コンパイルで落ちる" "1" "$rc" \
	"$(grep -o 'slot [0-9]* ([a-z_]*) type differs' "$T/w/cc.log" | head -1)"

#  ---- PC-5: offsetof だけの契約は同じ改変を**見逃す**（always-pass の実演） ----
grep -v '__builtin_types_compatible_p' "$T/w/contract.h" > "$T/w/contract_offsonly.h"
rc="$(run_cc "$T/w/contract_offsonly.h")"
report "PC-5 offsetof だけの契約は PC-4 を見逃す" "0" "$rc" "(=> 型検査 (iii) が要る)"

#  ---- PC-6: 生成物の陳腐化（A を変えて再生成しない） ----
reset_tree
run_py emit >/dev/null
sed -i 's|int (\*_h_restart_host)(void);|int (*_h_restart_host)(void);\n int (*_h_selftest_extra_slot)(void);|' "$T/w/a.h"
sed -i 's|int (\*_h_restart_host)(void);|int (*_h_restart_host)(void);\n\tint (*_h_selftest_extra_slot)(void);|' "$T/w/b.h"
rc="$(run_py verify)"; report "PC-6 生成物の陳腐化（A/B を揃えて増やした）" "1" "$rc"

#  ---- PC-7: 検査不能を「合格」に読み替えない ----
reset_tree
rm -f "$T/w/a.h"
rc="$(run_py verify)"; report "PC-7 ヘッダが無い＝検査不能（0 ではない）" "2" "$rc"

echo
if [ "$NG" -eq 0 ]; then
	echo "a1_p4_hosted_vtable_selftest: ALL PASS"
	exit 0
fi
echo "a1_p4_hosted_vtable_selftest: **どれかが期待と違う**" >&2
exit 1
