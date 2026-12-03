#!/bin/bash
#
#  ESP32-P4: テスト用割込み番号（INTNO1/2/3）が他用途と衝突していないことの機械照合
#  ==========================================================================
#  ESP32-P4 統合 段5（2026-08-15）。判定基準: 非公開作業記録/20260815-p4-stage5/AC.md AC-4b
#
#  なぜ要るか:
#    段5 で `target_test.h` に INTNO2/INTNO3 を足した。番号の選定は「空いていそう」
#    という**読み**で決まるが、読みは腐る——別の段が線を足したときに、
#    ここは黙って壊れる（cfg は同じ線への二重 CFG_INT なら止めるが、
#    片方が cfg を通らない経路（chip 層が直接叩く線・IDF 慣行の予約）だと
#    **エラーにならない衝突**になる）。だから毎回機械で照合する。
#
#  何を見るか（すべて**現物から抽出**する。表を手で写さない）:
#    - INTNO1/2/3            fmp3/target/m5stamp_esp32p4_gcc/target_test.h
#    - INTNO_UNOPTED         fmp3/fmp3_core/test/test_dcre5.h（INTNO1 + 1。
#                            「有効範囲内だが登録されていない番号」としてテストが使う
#                            ＝**登録してはいけない**線）
#    - SIO（USB-Serial/JTAG） fmp3/target/m5stamp_esp32p4_gcc/target_syssvc.h の INTNO_SIO
#    - EMAC（Ethernet・段E）  esp/eth/os/fmp3_eth_pools.h の INTNO_EMAC
#    - CLIC 割込み確保シムのスロット（C-1・2026-08-15）
#                            esp/shim/esp_shim_intr_clic_lines.h の
#                            ESP_SHIM_CLIC_INTR_NSLOT / _LINE0.._LINE<N-1>
#                            **これらは CFG_INT を通る**ので cfg の重複検査でも
#                            捕まるが、捕まるのは「シムをリンクした構成」だけで
#                            ある（既定は A1_P4_CLIC_INTR=OFF）。テスト線や
#                            EMAC 線を後から動かしたときに、**シムを OFF で
#                            建てている限り誰も気づかない**——だからここで見る。
#    - IPI / tick            fmp3/arch/riscv_gcc/esp32p4/esp32p4.h の
#                            CLIC_INTNO_MSIP / CLIC_INTNO_MTIMER（CFG_INT を通らず
#                            chip_kernel_impl.c が直接 CTL を設定する線）
#    - 線数の上限            同 esp32p4.h の CLIC_TNUM_INTNO（有効な線は 1..CLIC_TNUM_INTNO-1）
#
#  手で持っている表（＝抽出できないもの。出典つき・増やすときは README に理由を書く）:
#    - 22        IDF が「割込みマトリクスの切断先」に使う外部線 6（線 22）。
#                fmp3/arch/riscv_gcc/esp32p4/idf_riscv_intr_impl.md:123,263
#                裏取り（2026-08-15・C-1）: esp-idf の C 経路
#                components/riscv/interrupt_clic.c の intr_matrix_route() は
#                受け取った番号に RV_EXTERNAL_INT_OFFSET(16) を足して
#                interrupt_clic_ll_route() へ渡す。intr_alloc.c の
#                INT_MUX_DISABLED_INTNO は 6 なので、着地は CLIC 線 22 である。
#                （ROM 側 esp_rom_route_intr_matrix = ROM intr_matrix_set が
#                 内部で +16 するかは**未確認**。本 repo のコードは MAP へ
#                 直接書くので、この不確実性は持ち込まない。）
#    - 40..44    IDF の vectors_clic.S が予約する外部線 24..28
#                （T1WDT / CACHEERR / MEMPROT / ASSIST_DEBUG / IPC_ISR）。同 :157-158
#    - 47        SDMMC が使う慣行（esp/eth/os/fmp3_eth_pools.h:132-134 の記録）
#    これらは **本 repo の FMP3 単体ビルドでは実際には走っていない**が、
#    seam と IDF 由来コードの共存を考えて避ける（安全側）。
#
#  使い方:
#    bash cmake/a1_p4_intno_audit.sh [<target_test.h>]
#  終了コード: 0=衝突なし / 1=衝突・範囲外・重複 / 2=検査できない（抽出に失敗）
#
set -u
HERE="$(cd "$(dirname "$0")" && pwd -P)"
REPO="$(cd "$HERE/.." && pwd -P)"

TT="${1:-$REPO/fmp3/target/m5stamp_esp32p4_gcc/target_test.h}"
SYSSVC="$REPO/fmp3/target/m5stamp_esp32p4_gcc/target_syssvc.h"
ETH="$REPO/esp/eth/os/fmp3_eth_pools.h"
CHIP="$REPO/fmp3/arch/riscv_gcc/esp32p4/esp32p4.h"
DCRE5="$REPO/fmp3/fmp3_core/test/test_dcre5.h"
SHIM="$REPO/esp/shim/esp_shim_intr_clic_lines.h"

say() { echo "[p4-intno-audit] $*"; }
bad() { say "$*" >&2; }

for f in "$TT" "$SYSSVC" "$ETH" "$CHIP" "$DCRE5" "$SHIM"; do
    [ -f "$f" ] || { bad "検査できない: ファイルが無い: $f"; exit 2; }
done

#  `#define NAME  <10進数>` から数を取る（式は取らない＝取れなければ落とす）
num_of() {  # num_of <file> <name>
    sed -n "s/^[[:space:]]*#define[[:space:]]\+$2[[:space:]]\+[^0-9]*\([0-9]\+\).*$/\1/p" "$1" | head -1
}

SIO="$(num_of "$SYSSVC" INTNO_SIO)"
EMAC="$(num_of "$ETH" INTNO_EMAC)"
MSIP="$(num_of "$CHIP" CLIC_INTNO_MSIP)"
MTIM="$(num_of "$CHIP" CLIC_INTNO_MTIMER)"
NINT="$(num_of "$CHIP" CLIC_TNUM_INTNO)"
for v in SIO EMAC MSIP MTIM NINT; do
    eval "x=\$$v"
    [ -n "$x" ] || { bad "検査できない: $v を抽出できなかった（ヘッダの書式が変わった？）"; exit 2; }
done
MAXNO=$(( NINT - 1 ))

#  INTNO_UNOPTED は式（INTNO1 + 1）なので、式であることを確かめてから計算する
grep -qE '^[[:space:]]*#define[[:space:]]+INTNO_UNOPTED[[:space:]]+\(INTNO1[[:space:]]*\+[[:space:]]*1\)' "$DCRE5" \
    || { bad "検査できない: test_dcre5.h の INTNO_UNOPTED が (INTNO1 + 1) ではない"; exit 2; }

#  テスト用 INTNO（在るものだけ）
declare -A TESTNO=()
for n in 1 2 3 4; do
    v="$(num_of "$TT" "INTNO$n")"
    [ -n "$v" ] && TESTNO[$n]="$v"
done
[ "${#TESTNO[@]}" -ge 1 ] || { bad "検査できない: target_test.h から INTNO を 1 つも抽出できなかった"; exit 2; }

UNOPTED=$(( ${TESTNO[1]:-0} + 1 ))

#
#  CLIC 割込み確保シムのスロット（C-1・2026-08-15）。
#  NSLOT を先に取り、**その本数ぶんの LINE が実在すること**を確かめる
#  （NSLOT を上げて LINE を足し忘れる／その逆を、ヘッダ側の #error とは
#   独立にここでも捕まえる。片方が壊れても検査が残る）。
#
SHIM_NSLOT="$(num_of "$SHIM" ESP_SHIM_CLIC_INTR_NSLOT)"
[ -n "$SHIM_NSLOT" ] || { bad "検査できない: ESP_SHIM_CLIC_INTR_NSLOT を抽出できなかった"; exit 2; }
[ "$SHIM_NSLOT" -ge 1 ] || { bad "検査できない: ESP_SHIM_CLIC_INTR_NSLOT=$SHIM_NSLOT が 1 未満"; exit 2; }
declare -A SHIMNO=()
i=0
while [ "$i" -lt "$SHIM_NSLOT" ]; do
    v="$(num_of "$SHIM" "ESP_SHIM_CLIC_INTR_LINE$i")"
    [ -n "$v" ] || { bad "検査できない: ESP_SHIM_CLIC_INTR_LINE$i を抽出できなかった（NSLOT=$SHIM_NSLOT なのに定義が無い）"; exit 2; }
    SHIMNO[$i]="$v"
    i=$(( i + 1 ))
done
#  余分な LINE（NSLOT より多く定義されている）も検査できない状態とみなす
if [ -n "$(num_of "$SHIM" "ESP_SHIM_CLIC_INTR_LINE$SHIM_NSLOT")" ]; then
    bad "検査できない: ESP_SHIM_CLIC_INTR_LINE$SHIM_NSLOT が在るのに NSLOT=$SHIM_NSLOT（表と食い違い）"
    exit 2
fi

#  外部線の下限（割込みマトリクスから駆動できるのは外部線だけ）
EXTOFF="$(num_of "$CHIP" CLIC_EXT_OFFSET)"
[ -n "$EXTOFF" ] || { bad "検査できない: CLIC_EXT_OFFSET を抽出できなかった"; exit 2; }

#  予約線（name:number の並び）
RES=()
RES+=("SIO(USB-Serial/JTAG):$SIO")
RES+=("EMAC(Ethernet 段E):$EMAC")
RES+=("IPI(CLINT msip):$MSIP")
RES+=("tick(CLINT mtime):$MTIM")
RES+=("INTNO_UNOPTED(test_dcre5 が「未登録」に使う):$UNOPTED")
RES+=("IDF:matrix切断先:22")
for i in 40 41 42 43 44; do RES+=("IDF:vectors_clic予約:$i"); done
RES+=("SDMMC(慣行):47")
#  シムのスロットも予約線として扱う（テスト線が後から動いて重なるのを捕まえる）
for i in "${!SHIMNO[@]}"; do RES+=("CLIC割込み確保シム:slot$i:${SHIMNO[$i]}"); done

say "抽出: 有効線 1..$MAXNO / 外部線は $EXTOFF.. / SIO=$SIO EMAC=$EMAC IPI=$MSIP tick=$MTIM UNOPTED=$UNOPTED"
for n in "${!TESTNO[@]}"; do say "  INTNO$n = ${TESTNO[$n]}"; done
say "  CLIC割込み確保シム: NSLOT=$SHIM_NSLOT 線=$(for i in "${!SHIMNO[@]}"; do printf '%s ' "${SHIMNO[$i]}"; done)"

NG=0
CHECKED=0

#  (1) 範囲
for n in "${!TESTNO[@]}"; do
    v="${TESTNO[$n]}"
    CHECKED=$((CHECKED+1))
    if [ "$v" -lt 1 ] || [ "$v" -gt "$MAXNO" ]; then
        bad "NG: INTNO$n=$v は有効範囲 1..$MAXNO の外"; NG=$((NG+1))
    fi
done

#  (2) テスト用どうしの重複
for a in "${!TESTNO[@]}"; do
    for b in "${!TESTNO[@]}"; do
        [ "$a" -lt "$b" ] || continue
        CHECKED=$((CHECKED+1))
        if [ "${TESTNO[$a]}" = "${TESTNO[$b]}" ]; then
            bad "NG: INTNO$a と INTNO$b が同じ線 ${TESTNO[$a]}"; NG=$((NG+1))
        fi
    done
done

#  (3) 予約線との衝突（INTNO1 は既存の割当てなので UNOPTED 自身とは比べない）
for n in "${!TESTNO[@]}"; do
    v="${TESTNO[$n]}"
    for r in "${RES[@]}"; do
        rn="${r%:*}"; rv="${r##*:}"
        CHECKED=$((CHECKED+1))
        if [ "$v" = "$rv" ]; then
            bad "NG: INTNO$n=$v が $rn と衝突"; NG=$((NG+1))
        fi
    done
done

#
#  (4) シムのスロットが「外部線」の範囲に在ること（C-1・2026-08-15）。
#  下限が 1 ではなく CLIC_EXT_OFFSET(16) なのは、**割込みマトリクスから
#  駆動できるのは外部線だけ**だからである。内部線（0..15）を選ぶと
#  「配線したのに永久に来ない」割込みができ、しかも黙って出来上がる。
#
for i in "${!SHIMNO[@]}"; do
    v="${SHIMNO[$i]}"
    CHECKED=$((CHECKED+1))
    if [ "$v" -lt "$EXTOFF" ] || [ "$v" -gt "$MAXNO" ]; then
        bad "NG: シムのスロット$i=$v は外部線の範囲 $EXTOFF..$MAXNO の外"; NG=$((NG+1))
    fi
done

#  (5) シムのスロット同士の重複
for a in "${!SHIMNO[@]}"; do
    for b in "${!SHIMNO[@]}"; do
        [ "$a" -lt "$b" ] || continue
        CHECKED=$((CHECKED+1))
        if [ "${SHIMNO[$a]}" = "${SHIMNO[$b]}" ]; then
            bad "NG: シムのスロット$a とスロット$b が同じ線 ${SHIMNO[$a]}"; NG=$((NG+1))
        fi
    done
done

#
#  (6) シムのスロットと、それ以外の予約線・テスト線との衝突。
#  RES には (4)(5) で見たシム自身も入っているので、**自分自身とは比べない**
#  （比べると必ず 1 件ヒットして always-fail になる）。
#
for i in "${!SHIMNO[@]}"; do
    v="${SHIMNO[$i]}"
    for r in "${RES[@]}"; do
        rn="${r%:*}"; rv="${r##*:}"
        case "$rn" in
            CLIC割込み確保シム:*) continue ;;
        esac
        CHECKED=$((CHECKED+1))
        if [ "$v" = "$rv" ]; then
            bad "NG: シムのスロット$i=$v が $rn と衝突"; NG=$((NG+1))
        fi
    done
    for n in "${!TESTNO[@]}"; do
        CHECKED=$((CHECKED+1))
        if [ "$v" = "${TESTNO[$n]}" ]; then
            bad "NG: シムのスロット$i=$v が INTNO$n と衝突"; NG=$((NG+1))
        fi
    done
done

#  対象 0 件で成功しない（always-pass を作らない）
[ "$CHECKED" -ge 1 ] || { bad "検査できない: 比較が 0 件"; exit 2; }

if [ "$NG" -ne 0 ]; then
    bad "NG: 衝突 $NG 件（比較 $CHECKED 件）"
    exit 1
fi
say "OK: 衝突なし（テスト用 ${#TESTNO[@]} 本 / シム ${#SHIMNO[@]} 本 / 予約 ${#RES[@]} 件 / 比較 $CHECKED 件）"
exit 0
