#!/usr/bin/env bash
#
#  非破壊JTAG診断（halt後にresumeしない版）。SP破壊クラッシュの再現調査
#  （非公開作業記録/20260709-ble-bt4-connection/crash-evidence/crash-20260710-0300.md）
#  専用。両コアをhaltしレジスタを読むだけで、resumeするかどうかは呼び出し側が
#  読取り結果を見てから判断する（SPが破壊されている状態でresumeするのは危険な
#  ため、本スクリプトは常にhaltのままopenocdセッションを終了する。健全なら
#  呼び出し側が別途resumeスクリプトを叩くか、単純にハードリセットする）。
#
#  使い方: esp/boot/jtag_halt_check_noresume.sh
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
SERIAL="${JTAG_SERIAL:-$(dut_mac_uc 402c)}"
OCD="$HOME/tools/espressif/tools/openocd-esp32/v0.12.0-esp32-20260703/openocd-esp32"

"$OCD/bin/openocd" -s "$OCD/share/openocd/scripts" -f board/esp32s3-builtin.cfg \
  -c "adapter serial $SERIAL" \
  -c "init" \
  -c "targets esp32s3.cpu0" -c "halt" \
  -c "echo {===CPU0===}" \
  -c "reg pc" -c "reg a0" -c "reg a1" -c "reg a2" -c "reg a3" -c "reg a4" \
  -c "reg ps" -c "reg lbeg" -c "reg lend" -c "reg lcount" \
  -c "reg windowbase" -c "reg windowstart" \
  -c "targets esp32s3.cpu1" -c "halt" \
  -c "echo {===CPU1===}" \
  -c "reg pc" -c "reg a0" -c "reg a1" -c "reg a2" -c "reg a3" -c "reg a4" \
  -c "reg ps" -c "reg lbeg" -c "reg lend" -c "reg lcount" \
  -c "reg windowbase" -c "reg windowstart" \
  -c "shutdown"
