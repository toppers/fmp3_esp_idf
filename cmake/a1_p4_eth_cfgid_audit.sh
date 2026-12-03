#!/bin/bash
#
#  eth/lwip の静的プール ID が「生成された kernel_cfg.h の値」で通っていることの実測
#  ==========================================================================
#  段E（2026-08-15）。
#
#  【何を疑っているか】`fmp3_eth_pools.c` / `fmp3_lwip_pools.c` は kernel_cfg.h を
#  include せず、`#ifndef FMP3_LWIP_SEM1` … でフォールバック値を持っている。
#  本 repo の cfg 採番はそのフォールバックと**一致しない**（実測）。
#  a1_p4_stage1.cmake が `-include kernel_cfg.h` を効かせているが、
#  **「効いているつもり」で外れているのが一番危ない**——ビルドは通り、
#  実行時に「存在しない ID を触る」形でだけ壊れる。
#
#  【どう測るか】「ソースを読んで大丈夫そう」ではなく、
#  **コンパイラが実際に使った値**を取る:
#    ninja から当該オブジェクトのコンパイル命令をそのまま採取し、
#    `-dM -E` を足して再実行して、最終的なマクロ定義を吐かせる。
#    それを kernel_cfg.h の値と 1 個ずつ突き合わせる。
#
#  使い方: bash cmake/a1_p4_eth_cfgid_audit.sh <build dir>
#  終了コード: 0=全一致 / 1=不一致 or 測れなかった
#
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
BUILD="${1:-}"
[ -n "$BUILD" ] || { echo "[p4-eth-cfgid] 使い方: $0 <build dir>" >&2; exit 1; }
BUILD="$(cd "$BUILD" && pwd -P)" || exit 1

KCFG="$BUILD/generated/kernel_cfg.h"
[ -f "$KCFG" ] || { echo "[p4-eth-cfgid] 中止: kernel_cfg.h が無い: $KCFG" >&2; exit 1; }
[ -f "$BUILD/build.ninja" ] || { echo "[p4-eth-cfgid] 中止: build.ninja が無い" >&2; exit 1; }
command -v ninja >/dev/null || { echo "[p4-eth-cfgid] 中止: ninja が無い" >&2; exit 1; }

TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT

fail=0; checked=0
for src in esp/eth/os/fmp3_eth_pools.c esp/eth/lwip_port/fmp3_lwip_pools.c; do
    #  当該ソースをコンパイルする ninja のターゲット（.obj）を探す
    obj="$(/usr/bin/grep -oE "[^ :]*$(basename "$src" .c)\.c\.obj" "$BUILD/build.ninja" | head -1)"
    [ -n "$obj" ] || { echo "[p4-eth-cfgid] 中止: $src のオブジェクトが build.ninja に無い" >&2; exit 1; }
    cmd="$(cd "$BUILD" && ninja -t commands "$obj" 2>/dev/null | tail -1)"
    [ -n "$cmd" ] || { echo "[p4-eth-cfgid] 中止: $src のコンパイル命令を採取できない" >&2; exit 1; }
    #  -o <obj> を捨てて -dM -E にする（オブジェクトは書き換えない）
    cmd="$(echo "$cmd" | sed 's#-o [^ ]*\.obj##; s#-c ##')"
    ( cd "$BUILD" && eval "$cmd -dM -E" ) > "$TMP/macros.txt" 2>/dev/null \
        || { echo "[p4-eth-cfgid] 中止: $src の -dM -E に失敗" >&2; exit 1; }

    #  kernel_cfg.h に載っている FMP3_ETH_*/FMP3_LWIP_* を全件突き合わせる
    while read -r name val; do
        got="$(/usr/bin/grep -E "^#define $name " "$TMP/macros.txt" | awk '{print $3}')"
        checked=$((checked+1))
        if [ "$got" != "$val" ]; then
            echo "[p4-eth-cfgid] 不一致: $name  kernel_cfg.h=$val  コンパイラが使った値=${got:-（未定義）}  ($src)" >&2
            fail=$((fail+1))
        fi
    done < <(/usr/bin/grep -E "^#define (FMP3_ETH_|FMP3_LWIP_)" "$KCFG" | awk '{print $2, $3}')
done

if [ "$checked" -eq 0 ]; then
    echo "[p4-eth-cfgid] 中止: 1 個も突き合わせられなかった（kernel_cfg.h に ID が無い？）" >&2
    exit 1
fi
if [ "$fail" -ne 0 ]; then
    echo "[p4-eth-cfgid] NG: $checked 件中 $fail 件が不一致" >&2
    exit 1
fi
echo "[p4-eth-cfgid] OK: $checked 件すべて kernel_cfg.h の値で通っている"
exit 0
