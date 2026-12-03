#!/bin/bash
#
#  「いまどの PC に居るか」を 1 コマンドで出す。
#
#  なぜ要るか（2026-07-30）: 開発 PC が 2 台あり、**どちらも hostname が `deskmini`**
#  （ASRock DeskMini は機種名）。引き継ぎ 8 がこれで PC を同定し、別 PC の環境記述
#  （symlink の有無・wifi golden の照合可否）をそのまま引き継いで誤読を招いた。
#
#  方針:
#   - **判定に使うのは `machine-id`**（インストール固有・不変）と **有線 NIC の MAC**。
#   - **生値は出さない**（sha256 の先頭 8 桁で照合する）。この出力は記録に貼るので、
#     ホストの MAC や machine-id をそのままリポジトリへ入れない。
#   - **IP は「便利な目印」**として出すが、**判定には使わない**（DHCP で変わる）。
#   - あわせて**作業環境の指紋**（リポジトリが symlink か実体か・`build/` に何が在るか・
#     USB の顔ぶれ・creds の有無）も出す。これが実際の作業に効く。
#
#  使い方: bash scripts/whichpc.sh
#
set -u
h() { printf '%s' "$1" | sha256sum | cut -c1-8; }

echo "==== どの PC か（判定に使う） ===="
mid="$(cat /etc/machine-id 2>/dev/null || echo unknown)"
printf '  machine-id(sha8) : %s\n' "$(h "$mid")"
for n in /sys/class/net/*; do
    d=$(basename "$n"); [ "$d" = lo ] && continue
    [ -d "$n/wireless" ] && continue
    printf '  有線NIC %-9s : %s (sha8)\n' "$d" "$(h "$(cat "$n/address" 2>/dev/null)")"
done
printf '  DMI product_name : %s\n' "$(cat /sys/class/dmi/id/product_name 2>/dev/null || echo '(読めない)')"
printf '  hostname         : %s   ← 判定に使わない（2 台とも同じ）\n' "$(hostname)"

echo
echo "==== 目印（判定には使わない） ===="
ip -4 -o addr show scope global 2>/dev/null | awk '{printf "  IP %-10s %s\n", $2, $4}'

echo
echo "==== 作業環境の指紋 ===="
lnk="$HOME/TOPPERS/esp32_s3"
if [ -L "$lnk" ]; then printf '  %-28s symlink -> %s\n' "$lnk" "$(readlink "$lnk")"
elif [ -d "$lnk" ]; then printf '  %-28s 実体ディレクトリ\n' "$lnk"
else printf '  %-28s 無い\n' "$lnk"; fi
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
printf '  creds(esp/boot/wifi_credentials.sh) : %s\n' \
    "$([ -f "$REPO/esp/boot/wifi_credentials.sh" ] && echo 在る || echo '無い（wifi の golden は照合できない）')"
for d in build/lx6-lock-unstable build/fbp-logs; do
    printf '  %-28s %s\n' "$d" "$([ -d "$REPO/$d" ] && echo 在る || echo 無い)"
done
printf '  uhubctl          : %s\n' "$(command -v uhubctl >/dev/null && echo 在る || echo 無い)"
printf '  Acroname 制御     : %s\n' "$([ -x "$HOME/bin/usbhub3c_ctl.py" ] && echo 在る || echo 無い)"

echo
echo "==== 挿さっている板（by-id・生値のまま。板の MAC は記録済みのもの） ===="
ls /dev/serial/by-id/ 2>/dev/null | sed 's/^/  /' || echo "  （無い）"
