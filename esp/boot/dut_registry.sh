# shellcheck shell=bash
#
#  実機の MAC 台帳を読む（source して使う）
#  ==========================================
#  2026-11-19。実機の MAC（＝USB-JTAG の by-id シリアル）は公開リポジトリに
#  載せない。実値はローカル専用の台帳 `esp/boot/dut_macs.local`（gitignore 済み）
#  に置き、台本は末尾 2 オクテット（4 桁）で引く:
#
#      source "$REPO/esp/boot/dut_registry.sh"
#      DUT_MAC="${DUT_MAC:-$(dut_mac 4a58)}"      # → xx:xx:xx:xx:4a:58 の形（小文字）
#      PORT=".../usb-Espressif_..._$(dut_mac_uc 4a58)-if00"   # 大文字
#
#  文書・コメント側は同じ板を `xx:xx:xx:xx:4a:58` と書く。
#
#  fail-closed:
#    - 台帳が無ければ source した時点で台本ごと止める（exit 1）。
#    - 末尾 4 桁に当たる板が台帳にちょうど 1 枚でなければ、呼んだ台本ごと止める
#      （コマンド置換の中から呼ばれても親を止めるため $$ へ TERM を送る）。
#      空文字を返して先へ進むと、MAC ガードや FORBIDDEN 一覧が黙って
#      「何とも一致しない」＝素通しに化けるため。
#
#  台帳の場所は FMP3_DUT_MACS で差し替えられる。書式は 1 行 1 MAC、`#` 以降は無視。

_dut_reg_file="${FMP3_DUT_MACS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_macs.local}"
if [ ! -r "$_dut_reg_file" ]; then
    echo "中止: 実機の MAC 台帳が無い: $_dut_reg_file" >&2
    echo "      （esp/boot/dut_macs.local.example を写して実機の MAC を書くこと）" >&2
    exit 1
fi
_DUT_MACS="$(sed -e 's/#.*//' "$_dut_reg_file" | tr 'A-F' 'a-f' \
    | /usr/bin/grep -oE '([0-9a-f]{2}:){5}[0-9a-f]{2}')"

#  dut_mac <末尾4桁>   例: dut_mac 4a58 → 台帳中の xx:xx:xx:xx:4a:58（小文字）
dut_mac() {
    local k m n
    k="$(printf '%s' "$1" | tr 'A-F' 'a-f')"
    case "$k" in
        [0-9a-f][0-9a-f][0-9a-f][0-9a-f]) ;;
        *) echo "中止: dut_mac の引数は 16 進 4 桁（指定=$1）" >&2; kill -TERM $$; exit 1 ;;
    esac
    m="$(printf '%s\n' "$_DUT_MACS" | /usr/bin/grep -E ":${k:0:2}:${k:2:2}\$")"
    n="$(printf '%s\n' "$m" | /usr/bin/grep -c .)"
    if [ "$n" != 1 ]; then
        echo "中止: MAC 台帳（$_dut_reg_file）に末尾 $1 の板が ${n} 枚（ちょうど 1 枚であること）" >&2
        kill -TERM $$; exit 1
    fi
    printf '%s' "$m"
}

#  dut_mac_uc <末尾4桁>  大文字綴り（udev の by-id / openocd の adapter serial の形）
dut_mac_uc() {
    local m
    m="$(dut_mac "$1")" || exit 1
    printf '%s' "$m" | tr 'a-f' 'A-F'
}

#  dut_kv <KEY>  台帳の `KEY=VALUE` 行の値（USB ハブのシリアル等、MAC 以外の個体識別子）。
#  無ければ dut_mac と同じく呼んだ台本ごと止める。
dut_kv() {
    local v
    v="$(sed -n "s/^[[:space:]]*$1=\\([^[:space:]#]*\\).*/\\1/p" "$_dut_reg_file" | tail -n 1)"
    if [ -z "$v" ]; then
        echo "中止: MAC 台帳（$_dut_reg_file）に $1= の行が無い" >&2
        kill -TERM $$; exit 1
    fi
    printf '%s' "$v"
}
