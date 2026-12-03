#!/usr/bin/env bash
#
#  BT-4調査（接続直後タイムアウト切断，非公開作業記録/20260709-ble-bt4-connection/
#  steering.md 追記8）で使用した、実機で稼働中のCPUクロックをJTAG経由で
#  非破壊的に実測するスクリプト。
#
#  手法：openocd + gdbで対象を「halt」→レジスタ/CCOUNTを読む→即座に
#  「resume」で走行再開、を2回（間に実時間WAIT_SEC秒の待ち）行い、
#  実時間で割ったCCOUNT差分から実効クロック周波数を直接算出する。
#  リセットは行わない（"mon halt"のみ、"mon reset halt"は使わない）ため、
#  advertising中や接続試行中など、任意の稼働中状態を壊さずに測れる。
#  ソフトウェア側の申告値（esp_clk_cpu_freq()等）に頼らない一次情報。
#
#  背景：ble_xipで実機のCPUクロックが意図した80MHz PLLではなく
#  XTAL/2(≈20MHz)に落ちたまま復帰しない不具合を、本スクリプトで
#  最初に検出した（SYSCLK_CONF SOC_CLK_SEL=0,PRE_DIV_CNT=1、かつ
#  実測レートも約20.6MHzで一致）。esp_bt_controller_enable()直後に
#  esp_wifi_clock_init_pll()を再アサートする修正（esp/app/ble_hs_smoke.c）
#  後は本スクリプトで約82.5MHz（≒80MHz、JTAG halt往復のオーバヘッド分の
#  誤差込み）を確認できる。
#
#  使い方: esp/boot/measure_cpu_clock_jtag.sh [WAIT_SEC] [ELF]
#    WAIT_SEC: 実時間の測定窓（既定5秒）。長いほど測定精度が上がる。
#    ELF     : シンボル解決用ELF（既定 build/ble_xip/fmp_xip.elf。
#              CCOUNT読み出し自体はシンボル非依存だが、gdbの起動に
#              ELFファイルの存在が必要）。
#    環境変数 SERIAL: 対象USB-JTAGのシリアル（＝MAC表記）。既定は
#              DevKitC-1 XX:XX:XX:XX:4A:58。
#
#  2026-07-17 修正（重要・安全）: 従来このスクリプトは openocd に
#    アダプタのシリアルを指定していなかったため、**openocdが最初に見つけた
#    USB-JTAGを勝手に掴んでいた**。実際、複数のESPボードが接続された現在の
#    環境で実行したところ、`esp_usb_jtag: serial (XX:XX:XX:XX:A7:44)` ＝
#    **hub 1-6 配下の別プロジェクトの機材（C5）を掴んだ**（TAP IDが
#    esp32s3と一致せず失敗したため実害は無かったが、掴むこと自体が
#    機材台帳の「別プロジェクトのハブは全ポート禁止」の違反にあたる）。
#    `adapter serial` で対象を明示的に固定する。
#
#  前提：実機に測定対象のイメージが書込み済みで、既にリセット後の
#  定常状態（advertising中等）まで進んでいること。書込み直後は
#  esp/boot/flash_and_capture_uart.shで起動ログを確認してから使うこと。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
ROOT="$(cd "$(dirname "$0")/.." && cd .. && pwd)"
WAIT_SEC="${1:-5}"
ELF="${2:-$ROOT/build/ble_xip/fmp_xip.elf}"
SERIAL="${SERIAL:-$(dut_mac_uc 4a58)}"	# 掴む相手を固定する（上のコメント参照）
OCD="$HOME/tools/espressif/tools/openocd-esp32/v0.12.0-esp32-20260703/openocd-esp32"
GDB="$(ls "$HOME"/tools/espressif/tools/xtensa-esp-elf-gdb/*/xtensa-esp-elf-gdb/bin/xtensa-esp32s3-elf-gdb 2>/dev/null | head -1)"

if [ ! -f "$ELF" ]; then
  echo "ELF not found: $ELF" >&2
  exit 1
fi
if [ -z "$GDB" ]; then
  echo "xtensa-esp32s3-elf-gdb not found under \$HOME/tools/espressif" >&2
  exit 1
fi

WORK="$(mktemp -d)"

"$OCD/bin/openocd" -s "$OCD/share/openocd/scripts" \
  -c "adapter serial $SERIAL" -f board/esp32s3-builtin.cfg \
  -c "init" >"$WORK/openocd.log" 2>&1 &
OCD_PID=$!

opened=0
for _ in $(seq 1 50); do
  if grep -q "Listening on port 3333 for gdb" "$WORK/openocd.log" 2>/dev/null; then opened=1; break; fi
  if ! kill -0 "$OCD_PID" 2>/dev/null; then break; fi
  sleep 0.2
done
if [ "$opened" != 1 ]; then
  echo "OPENOCD_OPEN_FAIL"
  cat "$WORK/openocd.log"
  kill "$OCD_PID" 2>/dev/null
  exit 1
fi

cat >"$WORK/s1.gdb" <<'EOF'
set pagination off
set confirm off
target remote :3333
mon halt
printf ">>SYSCLK_CONF 0x%08x\n", *(unsigned int*)0x600C0060
printf ">>CPU_PER_CONF 0x%08x\n", *(unsigned int*)0x600C0010
printf ">>CCOUNT_A 0x%08x\n", $ccount
mon resume
detach
quit
EOF
timeout 20 "$GDB" -q -batch -x "$WORK/s1.gdb" "$ELF" >"$WORK/g1.log" 2>&1

echo "=== halt#1 (register snapshot, then resume) ==="
cat "$WORK/g1.log"

echo "=== waiting ${WAIT_SEC}s of real wall-clock time while CPU runs freely ==="
T0=$(date +%s.%N)
sleep "$WAIT_SEC"
T1=$(date +%s.%N)
REAL_ELAPSED=$(awk -v a="$T0" -v b="$T1" 'BEGIN{printf "%.6f", b-a}')

cat >"$WORK/s2.gdb" <<'EOF'
set pagination off
set confirm off
target remote :3333
mon halt
printf ">>CCOUNT_B 0x%08x\n", $ccount
mon resume
detach
quit
EOF
timeout 20 "$GDB" -q -batch -x "$WORK/s2.gdb" "$ELF" >"$WORK/g2.log" 2>&1

echo "=== halt#2 (CCOUNT after real ${REAL_ELAPSED}s, then resume) ==="
cat "$WORK/g2.log"

kill "$OCD_PID" 2>/dev/null; wait "$OCD_PID" 2>/dev/null

CCA=$(grep -oE '>>CCOUNT_A 0x[0-9a-fA-F]+' "$WORK/g1.log" | awk '{print $2}')
CCB=$(grep -oE '>>CCOUNT_B 0x[0-9a-fA-F]+' "$WORK/g2.log" | awk '{print $2}')
SYSCLK=$(grep -oE '>>SYSCLK_CONF 0x[0-9a-fA-F]+' "$WORK/g1.log" | awk '{print $2}')
CPUPER=$(grep -oE '>>CPU_PER_CONF 0x[0-9a-fA-F]+' "$WORK/g1.log" | awk '{print $2}')

echo "=== SUMMARY ==="
echo "SYSCLK_CONF (0x600C0060) = $SYSCLK   (0x000a8400=PLL80MHz相当 / SOC_CLK_SEL bit10-11=0だとXTAL選択)"
echo "CPU_PER_CONF(0x600C0010) = $CPUPER"
echo "CCOUNT_A = $CCA"
echo "CCOUNT_B = $CCB"
echo "real_elapsed_sec = $REAL_ELAPSED"

if [ -n "$CCA" ] && [ -n "$CCB" ]; then
  python3 - "$CCA" "$CCB" "$REAL_ELAPSED" <<'PYEOF'
import sys
cca = int(sys.argv[1], 16)
ccb = int(sys.argv[2], 16)
real = float(sys.argv[3])
delta = (ccb - cca) & 0xFFFFFFFF
hz = delta / real
print(f"delta_cycles = {delta}")
print(f"measured_effective_Hz = {hz:.1f}")
print(f"measured_effective_MHz = {hz/1e6:.3f}")
PYEOF
else
  echo "CCOUNT読み取り失敗（work dir参照）"
fi

echo "work dir: $WORK"
