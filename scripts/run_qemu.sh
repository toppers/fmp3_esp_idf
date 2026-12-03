#!/bin/bash
#
#  QEMU(esp32s3マシンタイプ)でFMP3のELFを起動し、UART出力を採取する。
#
#  ELFをesptool.pyでフラッシュイメージに変換し、QEMUを一時停止状態
#  (-S)で起動、シリアル出力先のTCPソケットにクライアントを接続してから
#  QEMUモニタ経由で実行を再開する(サンドボックス環境では起動直後に
#  接続しないと、ブート完了までの出力を取りこぼすため。
#  非公開作業記録/20260706-arch-bringup/tasklist.mdの知見を反映)。
#
#  使い方: scripts/run_qemu.sh <ELFファイル> [採取秒数(既定8)]
#
set -eu

ELF="${1:?ELFファイルを指定してください}"
CAPTURE_SEC="${2:-8}"

REPO="$(cd "$(dirname "$0")/.." && pwd)"
ESPTOOL_PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
QEMU="$(ls -d "$HOME"/tools/espressif/tools/qemu-xtensa/*/qemu/bin/qemu-system-xtensa 2>/dev/null | sort | tail -1)"

[ -x "$QEMU" ] || { echo "QEMUが見つかりません: $QEMU（idf_tools.py install qemu-xtensaで導入）"; exit 1; }
[ -x "$ESPTOOL_PY" ] || { echo "esptool用Python venvが見つかりません: $ESPTOOL_PY"; exit 1; }
[ -f "$ELF" ] || { echo "ELFが見つかりません: $ELF"; exit 1; }

WORKDIR="$(mktemp -d)"
trap 'rm -rf "$WORKDIR"' EXIT

echo "[run_qemu] ELF -> フラッシュイメージ変換..."
"$ESPTOOL_PY" -m esptool --chip esp32s3 elf2image \
    --flash_mode dio --flash_size 2MB --flash_freq 80m \
    -o "$WORKDIR/app.bin" "$ELF" >/dev/null

"$ESPTOOL_PY" -m esptool --chip esp32s3 merge_bin \
    --output "$WORKDIR/flash.bin" --fill-flash-size 2MB \
    --flash_mode dio --flash_freq 80m --flash_size 2MB \
    0x0 "$WORKDIR/app.bin" >/dev/null

#  ---- TCP ポートの確保（BL-D-1 提案3） ----
#  以前は RANDOM で 30000-39999 から選ぶだけで、衝突しても黙って空の採取に
#  なっていた（非公開作業記録/20260814-bld1-qemu-incomplete/README.md PC-2b/PC-3）。
#  ここでは (a) 自スクリプト同士の衝突を flock で、(b) 他プロセスがすでに bind
#  している場合を実際の bind 試行で、両方弾く。取得できたポートは本スクリプトの
#  存続中 flock を保持し続ける（fd を閉じない＝プロセス終了時に自動解放）。
PORT_LOCK_DIR="${RUN_QEMU_PORT_LOCK_DIR:-${TMPDIR:-/tmp}/fmp3-esp-idf-qemu-ports}"
mkdir -p "$PORT_LOCK_DIR"

port_is_bindable() {
    #  実際に bind してすぐ閉じる（他プロセスが既に listen していれば失敗する）。
    "$ESPTOOL_PY" -c '
import socket, sys
p = int(sys.argv[1])
s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
try:
    s.bind(("127.0.0.1", p))
except OSError:
    sys.exit(1)
finally:
    s.close()
sys.exit(0)
' "$1" >/dev/null 2>&1
}

declare -A PORT_LOCK_FD
reserve_one_port() {
    local p="$1" fd
    exec {fd}>"$PORT_LOCK_DIR/$p.lock" 2>/dev/null || return 1
    if ! flock -n "$fd"; then
        eval "exec ${fd}>&-"
        return 1
    fi
    if ! port_is_bindable "$p"; then
        flock -u "$fd" 2>/dev/null || true
        eval "exec ${fd}>&-"
        return 1
    fi
    PORT_LOCK_FD[$p]="$fd"
    return 0
}
release_one_port() {
    local p="$1"
    local fd="${PORT_LOCK_FD[$p]:-}"
    [ -n "$fd" ] || return 0
    flock -u "$fd" 2>/dev/null || true
    eval "exec ${fd}>&-" 2>/dev/null || true
    unset "PORT_LOCK_FD[$p]"
}

SERIAL_PORT=""
MONITOR_PORT=""
#  RUN_QEMU_FORCE_PORT: 検証（positive control）専用フック。通常は未設定。
#  設定すると初回の候補としてのみ使う（既に予約済みなら通常どおり RANDOM へ逃げる）。
candidate="${RUN_QEMU_FORCE_PORT:-}"
attempt=0
while :; do
    attempt=$((attempt + 1))
    if [ "$attempt" -gt 200 ]; then
        echo "[run_qemu] 空きTCPポートが確保できません（$PORT_LOCK_DIR を確認）" >&2
        exit 1
    fi
    if [ -z "$candidate" ]; then
        candidate=$(( (RANDOM % 10000) + 30000 ))
    fi
    mon=$((candidate + 1))
    if reserve_one_port "$candidate" && reserve_one_port "$mon"; then
        SERIAL_PORT="$candidate"
        MONITOR_PORT="$mon"
        break
    fi
    release_one_port "$candidate"
    release_one_port "$mon"
    candidate=""
done

echo "[run_qemu] QEMU起動（一時停止状態、serial=$SERIAL_PORT, monitor=$MONITOR_PORT）..."
"$QEMU" -M esp32s3 -m 32M \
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

echo "[run_qemu] シリアル出力の採取を開始（${CAPTURE_SEC}秒間）..."
( timeout "$CAPTURE_SEC" bash -c "exec 3<>/dev/tcp/localhost/$SERIAL_PORT; cat <&3" \
    > "$WORKDIR/capture.txt" 2>&1 ) &
CAP_PID=$!
sleep 1

echo "[run_qemu] QEMUモニタ経由で実行再開..."
timeout 3 bash -c "exec 4<>/dev/tcp/localhost/$MONITOR_PORT; echo cont >&4; sleep 0.5" >/dev/null 2>&1 || true

wait "$CAP_PID" 2>/dev/null || true

echo "[run_qemu] ===== UART出力 ====="
cat "$WORKDIR/capture.txt"
echo "[run_qemu] ===================="

#  BL-D-1 提案1: 採取が空のときだけ QEMU 自身のログを表出する。
#  従来は $WORKDIR ごと trap で rm -rf され、bind 失敗等 QEMU 側の言い分が
#  事後追跡不能だった（非公開作業記録/20260814-bld1-qemu-incomplete/README.md 4節）。
#  判定ロジック（呼び出し元が grep する TTSP_RESULT 行）には影響しない
#  ——ここで追加するのは診断用の付記であり、TTSP_RESULT行を生成しない。
if [ ! -s "$WORKDIR/capture.txt" ]; then
    echo "[run_qemu] UART出力が空です。QEMU自身のログ（診断用）を表出します:"
    echo "[run_qemu] ===== QEMUログ(診断用) ====="
    cat "$WORKDIR/qemu.log" 2>/dev/null || true
    echo "[run_qemu] ============================"
fi
