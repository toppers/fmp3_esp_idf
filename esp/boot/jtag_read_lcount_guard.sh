#!/usr/bin/env bash
#
#  BT-4緊急クラッシュ調査（非公開作業記録/20260709-ble-bt4-connection/steering.md
#  追記9）で作成。稼働中の実機を非破壊的に(halt→レジスタ/メモリ読取→即
#  resume)JTAGで診断し、以下を両コア分取得する：
#    - PC/a0/a1/PS/LBEG/LEND/LCOUNT/WINDOWBASE/WINDOWSTART
#    - LCOUNT暴走ガード診断カウンタ（_kernel_lcount_guard_cnt/val/pc、
#      core_kernel_impl.c。core_support.Sの.Lret_do_restore/.Lret_l3int_r
#      が閾値超過を検知した回数・最後の異常値・そのときの復帰先PC）
#
#  シンボルアドレスはビルドごとに変わり得るため、ELFから毎回nmで解決する
#  （ハードコードしない）。resetは行わない（"halt"のみ）ため、advertising中
#  や接続試行中など任意の稼働中状態を壊さずに調べられる。
#
#  使い方: esp/boot/jtag_read_lcount_guard.sh [ELF]
#    ELF: シンボル解決用（既定 build/ble_xip/fmp_xip.elf）
#
#  出典：guard_cnt[prcidx]が単調増加していればLCOUNT暴走ガードが実際に
#  発動している証拠（val=0xFFFFFFFFなら既知のZOLラップ由来パターンと一致）。
#  クラッシュ直後に実機へ触れずまず本スクリプトで読むと、ハードリセット前の
#  最後の状態を保全できる。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
ROOT="$(cd "$(dirname "$0")/.." && cd .. && pwd)"
ELF="${1:-$ROOT/build/ble_xip/fmp_xip.elf}"
SERIAL="${JTAG_SERIAL:-$(dut_mac_uc 402c)}"
OCD="$HOME/tools/espressif/tools/openocd-esp32/v0.12.0-esp32-20260703/openocd-esp32"
NM="$(ls "$HOME"/tools/espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-nm 2>/dev/null | head -1)"

if [ ! -f "$ELF" ]; then
  echo "ELF not found: $ELF" >&2
  exit 1
fi
if [ -z "$NM" ]; then
  echo "xtensa-esp32s3-elf-nm not found under \$HOME/tools/espressif" >&2
  exit 1
fi

CNT_ADDR=$("$NM" "$ELF" 2>/dev/null | awk '$3=="_kernel_lcount_guard_cnt"{print $1}')
VAL_ADDR=$("$NM" "$ELF" 2>/dev/null | awk '$3=="_kernel_lcount_guard_val"{print $1}')
PC_ADDR=$("$NM" "$ELF" 2>/dev/null | awk '$3=="_kernel_lcount_guard_pc"{print $1}')
if [ -z "$CNT_ADDR" ] || [ -z "$VAL_ADDR" ] || [ -z "$PC_ADDR" ]; then
  echo "guard counter symbols not found in $ELF (older build without the LCOUNT guard?)" >&2
  exit 1
fi

"$OCD/bin/openocd" -s "$OCD/share/openocd/scripts" -f board/esp32s3-builtin.cfg \
  -c "adapter serial $SERIAL" \
  -c "init" \
  -c "targets esp32s3.cpu0" -c "halt" \
  -c "echo {===CPU0===}" \
  -c "reg pc" -c "reg a0" -c "reg a1" -c "reg a2" -c "reg a3" -c "reg a4" \
  -c "reg ps" -c "reg lbeg" -c "reg lend" -c "reg lcount" \
  -c "reg windowbase" -c "reg windowstart" \
  -c "echo {--- guard cnt/val/pc (prc1=idx0,prc2=idx1) ---}" \
  -c "mdw 0x$CNT_ADDR 2" \
  -c "mdw 0x$VAL_ADDR 2" \
  -c "mdw 0x$PC_ADDR 2" \
  -c "targets esp32s3.cpu1" -c "halt" \
  -c "echo {===CPU1===}" \
  -c "reg pc" -c "reg a0" -c "reg a1" -c "reg a2" -c "reg a3" -c "reg a4" \
  -c "reg ps" -c "reg lbeg" -c "reg lend" -c "reg lcount" \
  -c "reg windowbase" -c "reg windowstart" \
  -c "targets esp32s3.cpu0" -c "resume" \
  -c "targets esp32s3.cpu1" -c "resume" \
  -c "shutdown"
