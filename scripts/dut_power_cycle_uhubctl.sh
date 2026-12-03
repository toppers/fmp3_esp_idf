#!/bin/bash
#
#  VirtualHere USB Hub（PPPS）のポート電源を uhubctl で入切して DUT を復帰させる。
#
#  なぜ新設したか（2026-07-30）:
#    従来の `非公開作業記録/20260730-stageY-shape/dut-vbus-recover.sh` は
#    **Acroname USBHub3c 専用**（`~/bin/usbhub3c_ctl.py` ＋ port 5 ハードコード）で、
#    そのハブが無い環境では動かない。本 PC のハブは VirtualHere 4-Port Hub（PPPS）で、
#    Linux では uhubctl で制御する。判定の型（指紋 4 値・fail-closed）は引き継ぐ。
#
#  安全の要求（この順に厳しい）:
#    1. 同じバスに **触ってはいけない板**が居る（別プロジェクトの機材）。
#       => 対象ハブのどこかにそれが挿さっていたら **止める**（ALLOW_SHARED_HUB=1 で解除）。
#    2. 同じハブに **実験中の LX6** が居る。
#       => 対象ポートに DUT 以外のデバイスが居たら **止める**。
#    3. ハブの location（`1-5` 等）は挿し替えで変わる。
#       => **serial から location を毎回引く**（location を書かない）。
#
#  使い方:
#    DUT_SERIAL=XX:XX:XX:XX:73:84 HUB_SERIAL=0123456789ABCDEF HUB_PORT=1 \
#      bash scripts/dut_power_cycle_uhubctl.sh
#
#    DRYRUN=1 …                電源を動かさず、前提点検だけして終わる
#    ACTION=cycle|off|on       既定 cycle
#    OFF_SEC=5                 cycle の断時間（uhubctl -d）
#    WAIT_SEC=15               投入後、列挙されるまで待つ上限
#    FINGERPRINT=1             復帰後に esptool で指紋 4 値（46/4018/16MB/3.3V）を採る
#
#  注意: uhubctl はハブ以外のデバイスの serial を表示しない（udev 規則を VID 366b に
#  限定しているため）。したがって個体の同定は `/dev/serial/by-id` と sysfs で行う。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/../esp/boot/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u

DUT_SERIAL="${DUT_SERIAL:?DUT_SERIAL を指定すること（by-id に現れる個体のシリアル。例: XX:XX:XX:XX:73:84）}"
HUB_SERIAL="${HUB_SERIAL:?HUB_SERIAL を指定すること（uhubctl が表示するハブのシリアル）}"
HUB_PORT="${HUB_PORT:?HUB_PORT を指定すること（既定は持たない。取り違えると別の板を落とす）}"
ACTION="${ACTION:-cycle}"
OFF_SEC="${OFF_SEC:-5}"
WAIT_SEC="${WAIT_SEC:-15}"
DRYRUN="${DRYRUN:-0}"
FINGERPRINT="${FINGERPRINT:-0}"
ALLOW_SHARED_HUB="${ALLOW_SHARED_HUB:-0}"

#  触ってはいけない板（by-id に現れる文字列で照合する）
UNTOUCHABLE="${UNTOUCHABLE:-$(dut_mac_uc f164)}"

say() { echo "[PWR] $*"; }
die() { echo ""; echo "中止: $*" >&2; exit 1; }

command -v uhubctl >/dev/null || die "uhubctl が無い"

# ------------------------------------------------------------ 1. ハブの location を serial から引く
ALL="$(uhubctl 2>&1)" || die "uhubctl が失敗した: $ALL"
case "$ALL" in
    *"permission problems"*) die "uhubctl に権限が無い（udev 規則 52-uhubctl-virtualhere.rules を入れること）" ;;
esac

#  "Current status for hub 1-5 [366b:0004 ... 0123456789ABCDEF, USB 2.10, 4 ports, ppps]"
#                            ^^^ $5 が location。
#  2026-07-30: ここを $6 と書いていたため location が "366b:0004" になり、
#  以降の devpath 照合が常に不一致 => **不触板ガードも DUT 以外ガードも空振りしていた**
#  （NC3/NC4 が発火しないことで気づいた。fail-open のバグだった）。
#  => 抽出結果の**形**を検査して、合わなければ止める（fail-closed）。
LOC="$(printf '%s\n' "$ALL" | awk -v s="$HUB_SERIAL" '
    /^Current status for hub/ && index($0, s) > 0 { print $5; exit }')"
[ -n "$LOC" ] || die "HUB_SERIAL=$HUB_SERIAL のハブが見つからない（挿さっているハブ一覧は uhubctl で確認）"
case "$LOC" in
    [0-9]*-[0-9]*) ;;
    *) die "location の抽出に失敗した（得られた値: '$LOC'）。uhubctl の出力書式が変わった疑い。何もしていない" ;;
esac
say "ハブ serial=$HUB_SERIAL -> location=$LOC（location は毎回引き直している）"

# ------------------------------------------------------------ 2. 触ってはいけない板が同じハブに居ないか
#  uhubctl は非ハブの serial を出さないので、by-id と sysfs で「どのハブのどのポートか」を引く。
untouchable_loc=""
for l in /dev/serial/by-id/*; do
    [ -e "$l" ] || continue
    case "$(basename "$l")" in
        *"$UNTOUCHABLE"*) ;;
        *) continue ;;
    esac
    dev="$(readlink -f "$l")"                       # /dev/ttyACM2
    tty="$(basename "$dev")"
    p="$(readlink -f "/sys/class/tty/$tty/device" 2>/dev/null)"
    #  …/usb1/1-6/1-6.2/1-6.2:1.0 のような形。1-6.2 = hub 1-6 の port 2
    untouchable_loc="$(printf '%s\n' "$p" | /usr/bin/grep -oE '/[0-9]+-[0-9]+(\.[0-9]+)+' | tail -1 | tr -d '/')"
    break
done
if [ -n "$untouchable_loc" ]; then
    say "触ってはいけない板 $UNTOUCHABLE は $untouchable_loc に居る"
    case "$untouchable_loc" in
        "$LOC".*)
            if [ "$ALLOW_SHARED_HUB" != "1" ]; then
                die "対象ハブ($LOC)に触ってはいけない板が挿さっている。何もしていない
  （どうしても必要なら ALLOW_SHARED_HUB=1。ただし別プロジェクトの機材である）"
            fi
            say "警告: ALLOW_SHARED_HUB=1 が指定されている（同じハブに不触板が居る）" ;;
    esac
else
    say "触ってはいけない板は by-id に現れていない（在/不在は故障の対照に使わない）"
fi

# ------------------------------------------------------------ 3. 対象ポートに DUT 以外が居ないか
target_devpath="$LOC.$HUB_PORT"
occupant=""
for l in /dev/serial/by-id/*; do
    [ -e "$l" ] || continue
    dev="$(readlink -f "$l")"; tty="$(basename "$dev")"
    p="$(readlink -f "/sys/class/tty/$tty/device" 2>/dev/null)"
    dp="$(printf '%s\n' "$p" | /usr/bin/grep -oE '/[0-9]+-[0-9]+(\.[0-9]+)+' | tail -1 | tr -d '/')"
    [ "$dp" = "$target_devpath" ] || continue
    occupant="$(basename "$l")"
    break
done

if [ -n "$occupant" ]; then
    case "$occupant" in
        *"$DUT_SERIAL"*) say "対象ポート $target_devpath に DUT が居る: $occupant" ;;
        *) die "対象ポート $target_devpath に **DUT 以外**が居る: $occupant
  期待した DUT_SERIAL=$DUT_SERIAL。ポート番号の取り違えを疑うこと。何もしていない" ;;
    esac
else
    say "対象ポート $target_devpath には何も列挙されていない（= 故障して消えた状態か、空か）"
fi

# ------------------------------------------------------------ 4. 前後で他ポートが動かないことを見るための記録
before="$(ls /dev/serial/by-id/ 2>/dev/null | sort)"

if [ "$DRYRUN" = "1" ]; then
    say "DRYRUN=1: 前提 OK（hub=$LOC port=$HUB_PORT action=$ACTION）。電源は動かしていない"
    exit 0
fi

# ------------------------------------------------------------ 5. 電源操作
say "uhubctl -l $LOC -p $HUB_PORT -a $ACTION -d $OFF_SEC"
out="$(uhubctl -l "$LOC" -p "$HUB_PORT" -a "$ACTION" -d "$OFF_SEC" 2>&1)" || {
    echo "$out" | sed 's/^/    /'; die "uhubctl が失敗した"
}
echo "$out" | sed 's/^/    /'

# ------------------------------------------------------------ 6. 列挙を待つ
if [ "$ACTION" = "off" ]; then
    say "ACTION=off なので列挙は待たない"
else
    ok=0
    for _ in $(seq 1 "$WAIT_SEC"); do
        sleep 1
        for l in /dev/serial/by-id/*; do
            [ -e "$l" ] || continue
            case "$(basename "$l")" in *"$DUT_SERIAL"*) ok=1 ;; esac
        done
        [ "$ok" = "1" ] && break
    done
    if [ "$ok" = "1" ]; then say "DUT が列挙された（$DUT_SERIAL）"
    else say "警告: ${WAIT_SEC}s 待っても DUT が列挙されない（Vbus 断では復帰しない様態かもしれない）"; fi
fi

# ------------------------------------------------------------ 7. 他ポートを巻き込んでいないことの確認
after="$(ls /dev/serial/by-id/ 2>/dev/null | sort)"
lost="$(comm -23 <(printf '%s\n' "$before") <(printf '%s\n' "$after") | /usr/bin/grep -v "$DUT_SERIAL" || true)"
if [ -n "$lost" ]; then
    echo "$lost" | sed 's/^/    /'
    die "DUT 以外のデバイスが消えた。ポート単位の操作になっていない疑い"
fi
say "他ポートは影響を受けていない（DUT 以外の by-id は前後で同一）"

# ------------------------------------------------------------ 8. 指紋 4 値（任意）
if [ "$FINGERPRINT" = "1" ]; then
    PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
    [ -n "$PY" ] || die "esptool 用 python が無い（指紋を採れない）"
    port=""
    for l in /dev/serial/by-id/*; do
        [ -e "$l" ] || continue
        case "$(basename "$l")" in *"$DUT_SERIAL"*) port="$l" ;; esac
    done
    [ -n "$port" ] || die "DUT の by-id が無い（指紋を採れない）"
    say "==== 指紋（read-only flash_id）===="
    O="$("$PY" -m esptool --chip esp32s3 --port "$port" --no-stub --after no_reset flash_id 2>&1 || true)"
    echo "$O" | /usr/bin/grep -iE "MAC:|Manufacturer|Device:|Detected flash size|voltage" | sed 's/^/    /'
    man="$(echo "$O" | /usr/bin/grep -oiE 'Manufacturer: *[0-9a-f]+' | /usr/bin/grep -oE '[0-9a-f]+$' | head -1)"
    dev2="$(echo "$O" | /usr/bin/grep -oiE 'Device: *[0-9a-f]+'      | /usr/bin/grep -oE '[0-9a-f]+$' | head -1)"
    siz="$(echo "$O" | /usr/bin/grep -oiE 'Detected flash size: *[0-9]+MB' | /usr/bin/grep -oiE '[0-9]+MB' | head -1)"
    vol="$(echo "$O" | /usr/bin/grep -oE '[0-9.]+V' | head -1)"
    if [ "${man:-}" = "46" ] && [ "${dev2:-}" = "4018" ] && [ "${siz:-}" = "16MB" ] && [ "${vol:-}" = "3.3V" ]; then
        say "健全（46/4018/16MB/3.3V）"
    else
        die "指紋が正常時（46/4018/16MB/3.3V）と違う: man=${man:-?} dev=${dev2:-?} size=${siz:-?} vol=${vol:-?}
  記録して人手（本体電源ボタン長押し）を検討すること"
    fi
fi
say "完了"
