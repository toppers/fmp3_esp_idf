#!/bin/bash
#
#  BL-C-2: 「カーネルメモリプールの freelist へ到達しない」ことの
#  リンク時 fail-closed 検査（2026-08-11）
#
#  使い方: a1_mempool_unreachable_audit.sh <NM> <OBJDUMP> <ELF>
#    NM      … xtensa 用 nm のフルパス
#    OBJDUMP … xtensa 用 objdump のフルパス
#    ELF     … リンク済みの ELF
#
#  終了コード: 0=到達不能（合格） / 1=到達しうる（要判断） / 2以上=監査の失敗
#
#  ------------------------------------------------------------------
#  何を検査するのか
#  ------------------------------------------------------------------
#  `fmp3_core/kernel/startup.c` の既定メモリプールは 2026-08-05 の pin 更新で
#  「バンプ＋完全一致サイズ freelist 再利用」になった。`free_mempool()` 自身の
#  コメント（:731-755）が失敗モードを開示している——**二重解放すると freelist に
#  自己循環ができ、サイズ不一致の要求で alloc_mempool の走査が無限ループして
#  カーネルロックを保持し続ける**（旧実装の bump のみの二重解放は count の帳簿が
#  狂うだけでハングしなかった）。ガードは意図的に入っていない。
#
#  本ポートがこれに到達しない根拠は 1 点に集約される:
#
#      mpk_valid == false  （= mpksz が 0、または mpk が NULL）
#
#  `alloc_mempool` / `free_mempool` への口は `malloc_mpk` / `aligned_alloc_mpk` /
#  `free_mpk` の 3 つだけで（`kernel_impl.h:326-352`）、いずれも
#  `if (mpk_valid)` で守られている。よって **mpksz==0 かつ mpk==NULL である限り、
#  freelist のコードは 1 度も実行されない。**
#
#  ⇒ 本監査は**リンク済み ELF の `_kernel_mpksz` / `_kernel_mpk` の実バイト**を
#     読む。ソースの grep ではなく**最終成果物**を見るのは、この repo の
#     「件数・値の正本は生成物である」という方針（CLAUDE.md）に合わせるため。
#
#  ------------------------------------------------------------------
#  なぜ grep ではないのか（設計判断）
#  ------------------------------------------------------------------
#  当初 `DEF_MPK` の宣言と `acre_*` へ NULL を渡す箇所を grep する案だった。
#  しかしそれは**必要条件の代理でしかない**（書き方を変えれば擦り抜ける）。
#  mpksz/mpk の実値はそれら全部の**結果**なので、これ 1 つで足りる。
#  検査は少ないほど壊れにくい。
#
#  ------------------------------------------------------------------
#  本監査の限界（先に書く。走らなかったことを合格にしない）
#  ------------------------------------------------------------------
#  (a) 「mpksz==0 ならプールは初期化されない」は `startup.c:186-193` の実装に
#      依存する。`fmp3_core` の pin を更新して初期化条件が変わったら、
#      本監査の前提が崩れる（そのときは本スクリプトを直すこと）。
#  (b) 本監査は**二重解放が無いこと**を検査しない。検査するのは
#      「freelist の失敗モードへ到達しないこと」だけである。
#      mpksz>0 にした瞬間、二重解放の有無は**別途**確認が要る。
#  (c) 記号が strip されている ELF では検査できない。その場合は 2 で落ちる
#      （黙って 0 を返さない）。
#
set -u

NM="${1:?usage: a1_mempool_unreachable_audit.sh <NM> <OBJDUMP> <ELF>}"
OBJDUMP="${2:?}"
ELF="${3:?}"

#  ---- fail-closed の前提点検 ----
if [ ! -x "$NM" ] && ! command -v "$NM" >/dev/null 2>&1; then
    echo "mempool到達性監査: nm が実行できない: $NM" >&2
    exit 2
fi
if [ ! -x "$OBJDUMP" ] && ! command -v "$OBJDUMP" >/dev/null 2>&1; then
    echo "mempool到達性監査: objdump が実行できない: $OBJDUMP" >&2
    exit 2
fi
if [ ! -f "$ELF" ]; then
    echo "mempool到達性監査: ELF が無い: $ELF" >&2
    exit 2
fi

SYMS="$(mktemp)" || exit 2
trap 'rm -f "$SYMS"' EXIT

if ! "$NM" "$ELF" > "$SYMS" 2>/dev/null; then
    echo "mempool到達性監査: nm 失敗: $ELF" >&2
    exit 2
fi
if [ ! -s "$SYMS" ]; then
    echo "mempool到達性監査: nm の出力が空（検査対象ゼロを合格にしない）: $ELF" >&2
    exit 2
fi

#  ---- _kernel_mpksz / _kernel_mpk の番地を得る ----
#  どちらも cfg 生成物 kernel_cfg.c が定義する const（.rodata）。
addr_of() {
    awk -v want="$1" '$3 == want { print $1; found=1 } END { exit(found?0:1) }' "$SYMS" | head -1
}

A_SZ="$(addr_of _kernel_mpksz)" || {
    echo "mempool到達性監査: _kernel_mpksz が ELF に無い（前提が崩れている）: $ELF" >&2
    exit 2
}
A_MPK="$(addr_of _kernel_mpk)" || {
    echo "mempool到達性監査: _kernel_mpk が ELF に無い（前提が崩れている）: $ELF" >&2
    exit 2
}

#  ---- 実バイトを読む（4 バイト・リトルエンディアン） ----
read_u32() {
    local a="$1" end out hex
    end="$(printf '0x%x' $((0x$a + 4)))"
    out="$("$OBJDUMP" -s --start-address=0x"$a" --stop-address="$end" "$ELF" 2>/dev/null \
           | awk -v a="$a" 'tolower($1) == tolower(a) { print $2; found=1 } END { exit(found?0:1) }')" || return 1
    [ -n "$out" ] || return 1
    #  objdump は big-endian 表記で 8 桁出す。xtensa は LE なのでバイト反転する。
    hex="${out:6:2}${out:4:2}${out:2:2}${out:0:2}"
    printf '%s' "$hex"
}

V_SZ="$(read_u32 "$A_SZ")" || {
    echo "mempool到達性監査: _kernel_mpksz の実バイトを読めない（@0x$A_SZ）" >&2
    exit 2
}
V_MPK="$(read_u32 "$A_MPK")" || {
    echo "mempool到達性監査: _kernel_mpk の実バイトを読めない（@0x$A_MPK）" >&2
    exit 2
}

#  ---- 判定 ----
#  mpk_valid = (mpksz > 0 && mpk != NULL)。どちらかが 0 なら到達不能。
if [ "$((16#$V_SZ))" -eq 0 ] || [ "$((16#$V_MPK))" -eq 0 ]; then
    echo "mempool到達性監査: OK（_kernel_mpksz=0x$V_SZ _kernel_mpk=0x$V_MPK ⇒ mpk_valid=false＝freelist へ到達しない）"
    exit 0
fi

cat >&2 <<EOM
mempool到達性監査: 検出 — カーネルメモリプールが有効になっている
    _kernel_mpksz = 0x$V_SZ
    _kernel_mpk   = 0x$V_MPK
    ELF           = $ELF

これは**ビルドの失敗ではなく、BL-C-2 の前提が変わったことの報告**である。

台帳 BL-C-2（docs/status.md）: 新カーネルの既定メモリプールは
「二重解放すると freelist に自己循環ができ、サイズ不一致の要求で alloc_mempool の
走査が無限ループしてカーネルロックを保持し続ける」という失敗モードを持ち、
ガードは意図的に入っていない（free_mempool() のコメントが自ら開示）。
本ポートはこれまで mpksz==0（プール未初期化）だったので到達経路が無かった。

mpksz>0 にしたなら、次を確認すること:
  1. free_mpk を呼ぶ全経路（dataqueue.c / mempfix.c / pridataq.c /
     task_manage.c）で同一番地の二重解放が起きないこと。
  2. シムが acre_* へ渡すバッファ（stk / dtqmb 等）の扱いが変わっていないこと。
  3. 確認できたら 非公開作業記録/20260811-blc2-doublefree/README.md と
     docs/status.md の BL-C-2 行を更新すること。

意図的にプールを使うと決めたのなら、-DA1_ALLOW_MEMPOOL=ON を明示すること
（そのビルドでは本監査を飛ばす）。
EOM
exit 1
