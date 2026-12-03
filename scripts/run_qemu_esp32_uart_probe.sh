#!/bin/bash
# [DEPRECATED 2026-07-16] Direct Boot XIP は seam 一本化に伴い退役。標準は build_seam_*/flash_seam_s3_lx6_esp32.sh。ロールバック用に残置。
#
#  QEMU(esp32マシンタイプ、無印ESP32/Xtensa LX6)でlx6_uart_int_probeを
#  起動し、シリアルへ3バイト注入してDPORT割込みマトリクス経由のUART0
#  受信割込みが機能することを確認する（run_qemu_esp32.shの入力注入版）。
#
#  scripts/run_qemu_esp32.shとの違い：シリアル出力の採取だけでなく、
#  ブート後に3バイト（既定 'A' 'B' 'C'）をシリアルTCPソケットへ書き込む。
#  UART受信割込みを検証するテスト（lx6_uart_int_probe）専用。
#
#  使い方: scripts/run_qemu_esp32_uart_probe.sh <ELFファイル> [採取秒数(既定8)]
#
set -eu

ELF="${1:?ELFファイルを指定してください}"
CAPTURE_SEC="${2:-8}"

ESPTOOL_PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
QEMU="$(ls -d "$HOME"/tools/espressif/tools/qemu-xtensa/*/qemu/bin/qemu-system-xtensa 2>/dev/null | sort | tail -1)"

[ -x "$QEMU" ] || { echo "QEMUが見つかりません: $QEMU"; exit 1; }
[ -x "$ESPTOOL_PY" ] || { echo "esptool用Python venvが見つかりません: $ESPTOOL_PY"; exit 1; }
[ -f "$ELF" ] || { echo "ELFが見つかりません: $ELF"; exit 1; }

WORKDIR="$(mktemp -d)"
trap 'rm -rf "$WORKDIR"' EXIT

echo "[run_qemu_esp32_uart_probe] ELF -> フラッシュイメージ変換..."
"$ESPTOOL_PY" -m esptool --chip esp32 elf2image \
    --flash_mode dio --flash_size 2MB --flash_freq 40m \
    -o "$WORKDIR/app.bin" "$ELF" >/dev/null

"$ESPTOOL_PY" -m esptool --chip esp32 merge_bin \
    --output "$WORKDIR/flash.bin" --fill-flash-size 2MB \
    --flash_mode dio --flash_freq 40m --flash_size 2MB \
    0x1000 "$WORKDIR/app.bin" >/dev/null

SERIAL_PORT=$(( (RANDOM % 10000) + 30000 ))
MONITOR_PORT=$(( SERIAL_PORT + 1 ))

echo "[run_qemu_esp32_uart_probe] QEMU起動（一時停止状態、serial=$SERIAL_PORT, monitor=$MONITOR_PORT）..."
"$QEMU" -M esp32 -m 4M \
    -semihosting \
    -drive file="$WORKDIR/flash.bin",if=mtd,format=raw \
    -nic user,model=open_eth \
    -nographic \
    -serial "tcp::$SERIAL_PORT,server,nowait" \
    -monitor "tcp::$MONITOR_PORT,server,nowait" \
    -S \
    > "$WORKDIR/qemu.log" 2>&1 &
QEMU_PID=$!
trap 'kill "$QEMU_PID" 2>/dev/null; wait "$QEMU_PID" 2>/dev/null; rm -rf "$WORKDIR"' EXIT

sleep 1

echo "[run_qemu_esp32_uart_probe] QEMUモニタ経由で実行再開..."
timeout 3 bash -c "exec 4<>/dev/tcp/localhost/$MONITOR_PORT; echo cont >&4; sleep 0.5" >/dev/null 2>&1 || true

echo "[run_qemu_esp32_uart_probe] シリアル出力の採取を開始し、起動待ち後に3バイト(A/B/C)を注入..."
timeout "$CAPTURE_SEC" bash -c "
    exec 3<>/dev/tcp/localhost/$SERIAL_PORT
    cat <&3 > '$WORKDIR/capture.txt' &
    CATPID=\$!
    sleep 2
    printf 'A' >&3
    sleep 0.3
    printf 'B' >&3
    sleep 0.3
    printf 'C' >&3
    wait \$CATPID
" || true

echo "[run_qemu_esp32_uart_probe] ===== UART出力 ====="
cat "$WORKDIR/capture.txt"
echo "[run_qemu_esp32_uart_probe] ===================="
