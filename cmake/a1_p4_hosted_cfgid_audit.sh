#!/bin/bash
#
#  esp-hosted 静的プールの cfg ID が「生成された kernel_cfg.h の値」で通っていることの実測
#  ==========================================================================
#  段7d（2026-08-16）。段E の `cmake/a1_p4_eth_cfgid_audit.sh` と**同型**である
#  （あちらは eth/lwip 用。二重管理を承知で別台本にしてあるのは、段E の
#   実績ある検査を 7d の都合で書き換えないため。**方式は同じ**）。
#
#  【何を疑っているか】`esp/p4hosted/p4hosted_pools.c` は kernel_cfg.h を
#  include せず、`#ifndef HOSTED_TSK1` … のフォールバック値を持っている。
#  そして **2026-08-16 の実測では、そのフォールバックが実際に使われていて、
#  本 repo の cfg 採番と食い違っていた**:
#
#      HOSTED_TSK1..8   フォールバック 2..9  / 生成 1..8   （8 本すべてずれ）
#      HOSTED_SEM1..16  フォールバック 5..20 / 生成 3..18  （16 本すべてずれ）
#      HOSTED_MTX*/DTQ*/ALM*                              （一致）
#
#  これが段 7c で観測された「`_h_thread_create` がスレッドを起こさない」の
#  正体である（隣のタスクを act_tsk していた。`act_tsk` は E_OK を返すので
#  **戻り値を見ても捕まらない**）。
#
#  【どう測るか】「ソースを読んで大丈夫そう」ではなく、
#  **コンパイラが実際に使った値**を取る:
#    ninja から当該オブジェクトのコンパイル命令をそのまま採取し、
#    `-dM -E` を足して再実行して、最終的なマクロ定義を吐かせる。
#    それを kernel_cfg.h の値と 1 個ずつ突き合わせる。
#
#  使い方: bash cmake/a1_p4_hosted_cfgid_audit.sh <build dir>
#  終了コード: 0=全一致 / 1=不一致 / **2=検査不能**（測れなかった）
#    ——「検査できなかった」を「合格」に読み替えないため 3 値にしてある。
#
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
BUILD="${1:-}"
[ -n "$BUILD" ] || { echo "[p4-hosted-cfgid] 使い方: $0 <build dir>" >&2; exit 2; }
[ -d "$BUILD" ] || { echo "[p4-hosted-cfgid] 検査できない: ビルドディレクトリが無い: $BUILD" >&2; exit 2; }
BUILD="$(cd "$BUILD" && pwd -P)" || exit 2

KCFG="$BUILD/generated/kernel_cfg.h"
[ -f "$KCFG" ] || { echo "[p4-hosted-cfgid] 検査できない: kernel_cfg.h が無い: $KCFG" >&2; exit 2; }
[ -f "$BUILD/build.ninja" ] || {
    echo "[p4-hosted-cfgid] 検査できない: build.ninja が無い（-G Ninja で建てること）" >&2; exit 2; }
command -v ninja >/dev/null || { echo "[p4-hosted-cfgid] 検査できない: ninja が無い" >&2; exit 2; }

TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT

SRC="esp/p4hosted/p4hosted_pools.c"

obj="$(/usr/bin/grep -oE "[^ :]*p4hosted_pools\.c\.obj" "$BUILD/build.ninja" | head -1)"
[ -n "$obj" ] || {
    echo "[p4-hosted-cfgid] 検査できない: $SRC のオブジェクトが build.ninja に無い" >&2
    echo "  （-DA1_P4_HOSTED=ON で建てた build を渡すこと）" >&2; exit 2; }

cmd="$(cd "$BUILD" && ninja -t commands "$obj" 2>/dev/null | tail -1)"
[ -n "$cmd" ] || { echo "[p4-hosted-cfgid] 検査できない: $SRC のコンパイル命令を採取できない" >&2; exit 2; }

#  -o <obj> を捨てて -dM -E にする（オブジェクトは書き換えない）
cmd="$(echo "$cmd" | sed 's#-o [^ ]*\.obj##; s#-c ##')"
( cd "$BUILD" && eval "$cmd -dM -E" ) > "$TMP/macros.txt" 2>/dev/null \
    || { echo "[p4-hosted-cfgid] 検査できない: $SRC の -dM -E に失敗" >&2; exit 2; }

#
#  kernel_cfg.h に載っている HOSTED_* を全件突き合わせる。
#  **突合せ対象を手で列挙しない**——kernel_cfg.h 側に在るものを全部見る。
#  （列挙すると、cfg にオブジェクトを足したときに検査だけが古くなる。）
#
fail=0; checked=0
while read -r name val; do
    got="$(/usr/bin/grep -E "^#define $name " "$TMP/macros.txt" | awk '{print $3}')"
    checked=$((checked+1))
    if [ "$got" != "$val" ]; then
        echo "[p4-hosted-cfgid] 不一致: $name  kernel_cfg.h=$val  コンパイラが使った値=${got:-（未定義）}" >&2
        fail=$((fail+1))
    fi
done < <(/usr/bin/grep -E "^#define HOSTED_" "$KCFG" | awk '{print $2, $3}')

if [ "$checked" -eq 0 ]; then
    echo "[p4-hosted-cfgid] 検査できない: 1 個も突き合わせられなかった（kernel_cfg.h に HOSTED_* が無い）" >&2
    exit 2
fi

if [ "$fail" -ne 0 ]; then
    echo "[p4-hosted-cfgid] NG: $checked 件中 $fail 件が不一致（$SRC）" >&2
    exit 1
fi
echo "[p4-hosted-cfgid] OK: $checked 件すべて一致（$SRC はコンパイラが kernel_cfg.h の値を使っている）"
exit 0
