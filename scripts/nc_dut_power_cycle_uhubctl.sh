#!/bin/bash
#
#  `scripts/dut_power_cycle_uhubctl.sh` の negative control / positive control。
#
#  なぜ台本にするか: 2026-07-30 に手打ちで撃ったとき、
#  **location の抽出を間違えていて NC3/NC4 が空振りした**（fail-open）。
#  「前提 OK」と出るのを見て初めて気づいた。=> 毎回同じ 5 本を機械的に撃つ。
#
#  実機の電源は動かさない（すべて DRYRUN=1 か、引数検査で落ちるところまで）。
#
#  使い方: bash scripts/nc_dut_power_cycle_uhubctl.sh
#          DUT_SER=… HUB_OK=… HUB_BAD=… PORT_DUT=… PORT_OTHER=… で上書き可
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../esp/boot/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"; cd "$REPO" || exit 1
S=scripts/dut_power_cycle_uhubctl.sh

DUT_SER="${DUT_SER:-$(dut_mac_uc 7384)}"          # CoreS3
HUB_OK="${HUB_OK:-$(dut_kv HUB_SERIAL_DUT)}"             # CoreS3 と LX6 が居るハブ
HUB_UNTOUCH="${HUB_UNTOUCH:-$(dut_kv HUB_SERIAL_UNTOUCH)}"   # 不触板が居るハブ
PORT_DUT="${PORT_DUT:-1}"                        # そのハブでの CoreS3 のポート
PORT_OTHER="${PORT_OTHER:-3}"                    # 同じハブの LX6 のポート

pass=0; fail=0
chk() {  # $1=ラベル $2=期待(FIRE|OK) $3=期待する語 …残りはコマンド
    lbl="$1"; want="$2"; word="$3"; shift 3
    out="$("$@" 2>&1)"; rc=$?
    hit=0; case "$out" in *"$word"*) hit=1 ;; esac
    if [ "$want" = "FIRE" ]; then
        if [ "$rc" -ne 0 ] && [ "$hit" = "1" ]; then
            printf '%-34s FIRED   rc=%s\n' "$lbl" "$rc"; pass=$((pass+1))
        else
            printf '%-34s NOT_FIRED rc=%s hit=%s\n' "$lbl" "$rc" "$hit"; fail=$((fail+1))
            printf '%s\n' "$out" | tail -3 | sed 's/^/      /'
        fi
    else
        if [ "$rc" -eq 0 ] && [ "$hit" = "1" ]; then
            printf '%-34s OK      rc=0\n' "$lbl"; pass=$((pass+1))
        else
            printf '%-34s FAIL   rc=%s hit=%s\n' "$lbl" "$rc" "$hit"; fail=$((fail+1))
            printf '%s\n' "$out" | tail -3 | sed 's/^/      /'
        fi
    fi
}

#  NC1: DUT_SERIAL 無し（既定を持たないこと）
chk "NC1-no-DUT_SERIAL" FIRE "DUT_SERIAL を指定" \
    env -u DUT_SERIAL HUB_SERIAL="$HUB_OK" HUB_PORT="$PORT_DUT" DRYRUN=1 bash "$S"

#  NC2: 存在しないハブ serial
chk "NC2-unknown-hub-serial" FIRE "が見つからない" \
    env DUT_SERIAL="$DUT_SER" HUB_SERIAL=DEADBEEF HUB_PORT="$PORT_DUT" DRYRUN=1 bash "$S"

#  NC3: 不触板が居るハブを対象にした（これが空振りしていた）
chk "NC3-hub-hosts-untouchable" FIRE "触ってはいけない板が挿さっている" \
    env DUT_SERIAL="$DUT_SER" HUB_SERIAL="$HUB_UNTOUCH" HUB_PORT=3 DRYRUN=1 bash "$S"

#  NC4: 対象ポートに DUT 以外が居る（これも空振りしていた）
chk "NC4-port-has-other-device" FIRE "DUT 以外" \
    env DUT_SERIAL="$DUT_SER" HUB_SERIAL="$HUB_OK" HUB_PORT="$PORT_OTHER" DRYRUN=1 bash "$S"

#  NC5: location の抽出が壊れたときに止まること（PATH に偽 uhubctl を置く）
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/uhubctl" <<'EOF'
#!/bin/bash
echo "Current status for hub WRONGFORMAT [366b:0004 VirtualHere Pty. Ltd. VirtualHere 4-Port Hub 0123456789ABCDEF, USB 2.10, 4 ports, ppps]"
echo "  Port 1: 0100 power"
EOF
chmod +x "$tmp/uhubctl"
chk "NC5-broken-uhubctl-format" FIRE "location の抽出に失敗" \
    env PATH="$tmp:$PATH" DUT_SERIAL="$DUT_SER" HUB_SERIAL="$HUB_OK" HUB_PORT="$PORT_DUT" DRYRUN=1 bash "$S"

#  PC: 正しい組み合わせ（DUT が居るハブ・ポート）で DRYRUN が通る
chk "PC-correct-target-dryrun" OK "前提 OK" \
    env DUT_SERIAL="$DUT_SER" HUB_SERIAL="$HUB_OK" HUB_PORT="$PORT_DUT" DRYRUN=1 bash "$S"

echo
echo "合格 $pass / 不合格 $fail"
[ "$fail" -eq 0 ] || exit 1
