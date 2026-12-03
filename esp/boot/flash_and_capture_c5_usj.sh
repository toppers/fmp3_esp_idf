#!/bin/bash
#
#  M5Stamp-C5 へ seam のイメージ(bootloader/ptable/app_xip.bin)を焼いて、
#  USB-Serial/JTAG コンソールを採取する。
#  ==========================================================================
#  計画 3 段2（2026-09-16）。判定基準: 非公開作業記録/20260915-c5-plan/stage2/AC.md
#
#  esp/boot/flash_and_capture_c6_usj.sh（C6 段2）を写して作った。C6 との違い:
#    - DUT は stampc5 のみ（M5Stamp-C5、BASE MAC xx:xx:xx:xx:ed:20）
#    - bootloader オフセットは **0x2000**（C6 は 0x0。esp-idf/components/bootloader/
#      Kconfig.projbuild:11 の既定。esp/boot/build_seam_c5_bootloader_esp32c5.sh が
#      sdkconfig から実測表示した CONFIG_BOOTLOADER_OFFSET_IN_FLASH=0x2000）
#    - **Direct Boot magic の消去**（DIRECTBOOT_ERASE=1 既定）: 段0 で flash 0x0 に asp3 の
#      Direct Boot magic（0xaedb041d x2）が残っていることが分かった。ROM は 0x0 の magic を
#      見ると 2nd-stage bootloader（0x2000）を飛ばして Direct Boot するので、bootloader を
#      焼く前に 0x0-0x1FFF（2 セクタ、bootloader の手前）を erase-region で消す。
#      書込みのたびに行う（冪等、2 セクタ）。DRYRUN でも表示する。DIRECTBOOT_ERASE=0 で
#      省略できる。復元（asp3 の Direct Boot 像へ戻す）は build/c5-backup の退避像の
#      先頭 0x2000 を書き戻す（手順は stage2/README.md。本台本は行わない）。
#    - esptool は **M5Stack core 同梱の esptool v5.2.0**
#      （~/.arduino15/packages/m5stack/tools/esptool_py/5.2.0/esptool、dash 形式の
#      サブコマンド）。理由: (1) 段0 で本 DUT の同定/退避に使った版そのもの、
#      (2) ESP32-C5 の stub を含む現行版、(3) IDF v5.5.4 同梱の esptool.py v4.12.0 も
#      esp32c5 を受理する（elf2image / image_info は両版で同一の結果 = 段2 README）が、
#      実機側の操作は新しい方に揃える。ESPTOOL 環境変数で差し替えられる。
#      モニタは C6 と同じ esp_idf_monitor（idf5.5 の python 環境）。
#    - 実機の同定は flash-id 1 回で行う（chip type / BASE MAC / flash size の 3 つが
#      同じ出力に出る。呼出しごとにチップがリセットされるので回数を増やさない）。
#    - 相手局 MAC/IPv4 のマスク層（段4 dispatch A、2026-09-16。段2 fix round 1 の
#      ルーリング「段4 で最初に live Wi-Fi を採取する前に写す」の実施）: C6 段4 の
#      c6_mask_peer_ids（MAC 形と TAHI/TALO の伏字、fail-closed の検査器、selftest）を
#      写した c5_mask_peer_ids に、arduino 側 capture_c6_usj.sh の 3 層（EUI-64、IPv4、
#      address=0x<8hex>）を足した。EXIT で redact_on_exit の**前**に $OUT + OUTDIR の
#      *.log/*.txt へ掛かる。DUT 自身の MAC と EUI-64 形（esptool が出す）だけは残す。
#      C5_MASK_SELFTEST=1 が positive control（下記）。
#
#  使い方:
#    bash esp/boot/flash_and_capture_c5_usj.sh
#  主な環境変数:
#    SEAM_BOOTLOADER/SEAM_PTABLE/SEAM_APP  既定パスの上書き（下記参照）
#    OUT          採取ログの出力先（既定 build/c5-capture.log）
#    CAPTURE_SEC  採取の最大秒数（既定 90）
#    MARKERS      これが出たら早期終了する ERE（既定は TTSP/例外の各マーカー
#                 + 5 回目の周期 tick "tick prc1 #5" + Wi-Fi アプリの終了 "wifi_sta: done"）
#    DRYRUN=1     焼かずに点検だけ（esptool flash-id の read-only 照合のみ。終わりに
#                 hard-reset で板をアプリへ戻す）
#    NOFLASH=1    焼かずに採取だけ（既に焼いてある物を見る。モニタ open のリセットのみ）
#    COLD=1       段5（真cold）専用 = **NORESET 経路**（S2-4）。esptool を一切呼ばない。
#                 電源断/投入は台本の外（uhubctl）で行い、本台本は by-id のポートを
#                 --no-reset で開いて CAPTURE_SEC の間だけ聴く。暗黙に NOFLASH=1。
#    DIRECTBOOT_ERASE=0  0x0-0x1FFF の消去を省く（既定 1 = 消す）
#    BOOTLOADER_OFF  bootloader の書込み先（既定 0x2000）。esp/boot/seam_c5/sdkconfig の
#                 CONFIG_BOOTLOADER_OFFSET_IN_FLASH と照合し、不一致なら焼く前に中止する
#                 （BOOTLOADER_OFF_OVERRIDE=1 で照合だけ迂回）。消去範囲は 0x0 から
#                 BOOTLOADER_OFF バイトで、0x2000 以外は中止（消し過ぎ/消し忘れの構造的防止）
#    C5_SELFTEST=1  実機に触らずゲートの positive control を回す（下記）
#    C5_MASK_SELFTEST=1  実機に触らずマスク層の positive control を回す（下記）
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"; cd "$REPO" || exit 1

#  採取ログの伏字化（fail-closed。他の採取台本と同じ作法）。段2 の hello/tick 採取では
#  creds 経路は無いが「この台本だけ検査を外した」という例外は作らない。
. "$REPO/esp/boot/redact_on_exit.sh" || exit 1

#  ---- 相手局 MAC / EUI-64 / IPv4 / address=0x<8hex> のマスク層（段4 dispatch A）----
#  redact_secrets.sh の針は creds（SSID/PASS/BSSID）から作られ、WIFI_STA_BSSID は
#  2026-08-13 以降空なので、AP 側 MAC は検査器の射程外だった（C6 段4 Task 6 の穴:
#  "CCMP mgmt frame from xx:xx:.." と "<ba-add> TAHI:0x.., TALO:0x.."）。さらに
#  arduino 側の C6 台本（capture_c6_usj.sh）が足した EUI-64（8 オクテット、先に処理
#  しないと "<PEER-MAC>:hh:hh" が残る）、IPv4 の dotted quad、"address=0x" + 8 hex
#  （lwIP の DHCP/DNS 表示）も伏せる。作法は同じ: 変換器（sed）と検査器（正規化 +
#  固定パターン grep）を別実装にし、EXIT で redact_on_exit の**前**に走らせる。検査器が
#  残存を見つけたら .UNREDACTED へ隔離して非 0（rc=93）で終える（fail-closed）。
#  検査器の前段（tr/sed）が落ちたら count は空 = 残存扱い（pipefail）。DUT 自身の MAC
#  （$DUT_MAC、本台本に平文で書いてある公開値）と、その EUI-64 形 hh:hh:hh:ff:fe:hh:hh:hh
#  （esptool の "MAC:" 行）だけは残す。C5_MASK_SELFTEST=1 が positive control。
_c5_peer_re='[0-9a-f][0-9a-f](:[0-9a-f][0-9a-f]){5}|ta(hi|lo):0x[0-9a-f]|\b[0-9]{1,3}(\.[0-9]{1,3}){3}\b|address=0x[0-9a-f]{8}'
#  DUT の綴り（小文字）: 6 オクテットと EUI-64。DUT_MAC 未設定なら空（全部伏せる側に倒れる）。
_c5_dut_forms_lc() {
    local m="${DUT_MAC:-}"
    [ -n "$m" ] || return 0
    m="$(printf '%s' "$m" | tr 'A-Z' 'a-z')"
    printf '%s\n' "$m" "${m:0:8}:ff:fe:${m:9}"
}
#  検査器（変換器とは別実装）: 小文字化して DUT の 2 綴りを消した上で、MAC 形 /
#  TAHI/TALO / IPv4 / address=0x<8hex> が残る行数を出す。前段が失敗したら空を出す。
c5_peer_ids_count() {
    local f="$1" lc eui out
    lc="$(_c5_dut_forms_lc | sed -n 1p)"; eui="$(_c5_dut_forms_lc | sed -n 2p)"
    out="$( set -o pipefail
            tr 'A-Z' 'a-z' < "$f" | sed -e "s/${eui:-__none__}//g" -e "s/${lc:-__none__}//g" \
              | { /usr/bin/grep -acE "$_c5_peer_re" || [ $? -eq 1 ]; } )" || return 1
    printf '%s\n' "$out"
}
#  検査 + 隔離（fail-closed）。残存があれば .UNREDACTED へ改名して 1 を返す。
c5_mask_check() {
    local f="$1" n
    n="$(c5_peer_ids_count "$f")" || n=""
    case "$n" in ''|*[!0-9]*) n="?" ;; esac
    if [ "$n" = "?" ] || [ "$n" -ne 0 ]; then
        echo "## c5_mask_peer_ids: 相手局 MAC/IPv4 の残存 $n 行（$f）。.UNREDACTED へ隔離。commit しないこと" >&2
        mv -f -- "$f" "$f.UNREDACTED"
        return 1
    fi
    return 0
}
c5_mask_peer_ids() {
    local f="$1"
    [ -f "$f" ] || return 0
    local lc eui lcU euiU
    lc="$(_c5_dut_forms_lc | sed -n 1p)"; eui="$(_c5_dut_forms_lc | sed -n 2p)"
    lcU="$(printf '%s' "$lc" | tr 'a-z' 'A-Z')"; euiU="$(printf '%s' "$eui" | tr 'a-z' 'A-Z')"
    #  変換器: DUT の綴りを退避 -> EUI-64（8 オクテット）-> MAC（6）-> TAHI/TALO -> IPv4 ->
    #  address=0x<8hex> を伏字 -> DUT の綴りを戻す。
    sed -i -E \
        -e "s/${eui:-__none__}/__C5_DUT_EUI_LC__/g" -e "s/${euiU:-__none__}/__C5_DUT_EUI_UC__/g" \
        -e "s/${lc:-__none__}/__C5_DUT_MAC_LC__/g"  -e "s/${lcU:-__none__}/__C5_DUT_MAC_UC__/g" \
        -e 's/([0-9A-Fa-f]{2}:){7}[0-9A-Fa-f]{2}/<PEER-MAC>/g' \
        -e 's/[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}/<PEER-MAC>/g' \
        -e 's/TAHI:0x[0-9A-Fa-f]+/TAHI:<PEER-MAC>/gI' -e 's/TALO:0x[0-9A-Fa-f]+/TALO:<PEER-MAC>/gI' \
        -e 's/\b[0-9]{1,3}(\.[0-9]{1,3}){3}\b/<IPv4>/g' \
        -e 's/address=0x[0-9A-Fa-f]{8}/address=<HEX32>/g' \
        -e "s/__C5_DUT_EUI_LC__/${eui:-}/g" -e "s/__C5_DUT_EUI_UC__/${euiU:-}/g" \
        -e "s/__C5_DUT_MAC_LC__/${lc:-}/g"  -e "s/__C5_DUT_MAC_UC__/${lcU:-}/g" "$f" || return 1
    c5_mask_check "$f"
}
c5_mask_on_exit() {
    local rc0=$? f bad=0
    local -a files=()
    local target_file="${REDACT_ON_EXIT_FILE:-${OUT:-}}"
    local target_dir="${REDACT_ON_EXIT_DIR:-${OUTDIR:-}}"
    [ -n "$target_file" ] && [ -f "$target_file" ] && files+=("$target_file")
    if [ -n "$target_dir" ] && [ -d "$target_dir" ]; then
        while IFS= read -r -d '' f; do files+=("$f"); done < <(
            find "$target_dir" -type f \( -name '*.log' -o -name '*.txt' \) -print0)
    fi
    for f in ${files[@]+"${files[@]}"}; do
        c5_mask_peer_ids "$f" || bad=1
    done
    if [ "$bad" -ne 0 ]; then
        [ "$rc0" -ne 0 ] && exit $rc0
        exit 93
    fi
    return $rc0
}
if [ "${C5_MASK_SELFTEST:-0}" = "1" ]; then
    #  positive control（実機には触らない）:
    #   (1) 検査器が未伏字の fixture で残存 5 行を数える（MAC 2 行 + EUI-64 1 + IPv4 1 + HEX32 1）
    #   (2) c5_mask_check（隔離枝）が非 0 を返し、fixture を .UNREDACTED へ改名する
    #   (3) 変換器が書けないとき c5_mask_on_exit が exit 93 になる（サブシェル）
    #   (4) 変換後は残存 0、DUT MAC と DUT EUI-64 は保持、伏字は PEER 4 / IPv4 1 / HEX32 1
    #   (5) DUT_MAC 未設定でも動く（DUT の 2 綴りも伏せる側に倒れる = PEER 6）
    #   (6) 検査器の前段が失敗したら count は空（0 ではない）= 残存扱い
    #   (7) 相手局の EUI-64 は丸ごと 1 つの <PEER-MAC> になる（":hh:hh" の尾を残さない）
    DUT_MAC="${DUT_MAC:-$(dut_mac ed20)}"
    _sd="$(mktemp -d)"; _st="$_sd/fixture.log"
    _dut_uc="$(echo "$DUT_MAC" | tr 'a-z' 'A-Z')"
    _dut_eui_lc="$(_c5_dut_forms_lc | sed -n 2p)"
    _fix() { printf 'port _%s-if00\nMAC:                %s\nCCMP mgmt frame from 12:34:56:ab:cd:ef used\n<ba-add> TAHI:0xabcd, TALO:0x12345678, x\npeer eui 12:34:56:ff:fe:ab:cd:ef seen\nnet: DHCP bound 192.168.10.23\nudp_client: address=0x0a0a0a0a\n' \
                 "$_dut_uc" "$_dut_eui_lc" > "$_st"; }
    _fail() { echo "selftest FAIL: $*" >&2; rm -rf "$_sd"; trap - EXIT; exit 1; }
    _fix
    _pre="$(c5_peer_ids_count "$_st")" || _fail "(1) 検査器が非 0 で終わった"
    [ "$_pre" = "5" ] || _fail "(1) 伏字前の残存が 5 行でない（$_pre）"
    c5_mask_check "$_st" 2>/dev/null && _fail "(2) 隔離枝が非 0 を返さない"
    [ ! -e "$_st" ] && [ -f "$_st.UNREDACTED" ] || _fail "(2) .UNREDACTED へ改名されていない"
    mv -f -- "$_st.UNREDACTED" "$_st"
    _ro="$_sd/ro"; mkdir -p "$_ro"; cp -f "$_st" "$_ro/fixture.log"; chmod 555 "$_ro"
    ( OUT="$_ro/fixture.log"; c5_mask_on_exit 2>/dev/null ); _rc=$?
    chmod 755 "$_ro"
    [ "$_rc" -eq 93 ] || _fail "(3) c5_mask_on_exit の rc が 93 でない（$_rc）"
    c5_mask_peer_ids "$_st" || _fail "(4) 変換後に残存"
    /usr/bin/grep -qF "${_dut_uc}-if00" "$_st" || _fail "(4) DUT MAC が消えた"
    /usr/bin/grep -qF "MAC:                ${_dut_eui_lc}" "$_st" || _fail "(4) DUT EUI-64 が消えた"
    [ "$(/usr/bin/grep -o '<PEER-MAC>' "$_st" | wc -l)" -eq 4 ] || _fail "(4) PEER の伏字が 4 箇所でない"
    [ "$(/usr/bin/grep -o '<IPv4>' "$_st" | wc -l)" -eq 1 ] || _fail "(4) IPv4 の伏字が 1 箇所でない"
    [ "$(/usr/bin/grep -o 'address=<HEX32>' "$_st" | wc -l)" -eq 1 ] || _fail "(4) HEX32 の伏字が 1 箇所でない"
    /usr/bin/grep -q '<PEER-MAC>:' "$_st" && _fail "(7) 相手局 EUI-64 の尾（<PEER-MAC>:hh:hh）が残った"
    _fix; ( unset DUT_MAC; c5_mask_peer_ids "$_st" ) || _fail "(5) DUT_MAC 未設定で失敗"
    [ "$(/usr/bin/grep -o '<PEER-MAC>' "$_st" | wc -l)" -eq 6 ] || _fail "(5) DUT_MAC 未設定時に 6 箇所伏せていない"
    _n="$(c5_peer_ids_count "$_sd/missing.log" 2>/dev/null)" && _fail "(6) 前段失敗で count が非 0 で終わらない"
    [ -z "$_n" ] || _fail "(6) 前段失敗で count が空でない（$_n）"
    echo "c5_mask_peer_ids selftest PASS: (1) 残存 5 行 (2) 隔離枝 rc!=0 + .UNREDACTED (3) 変換器失敗で on_exit rc=93 (4) 変換後 残存 0 / DUT MAC + EUI-64 保持 / PEER 4 IPv4 1 HEX32 1 (5) DUT_MAC 未設定でも動く（PEER 6） (6) 前段失敗は count 空 = 残存扱い (7) 相手局 EUI-64 は丸ごと 1 伏字"
    rm -rf "$_sd"; trap - EXIT; exit 0
fi
trap 'c5_mask_on_exit; redact_on_exit' EXIT

#  ---- 対象の板（ここを間違えたら他人の板を壊す。既定値は決め打ちにする）----
#
#    DUT=stampc5（既定、唯一）  M5Stamp-C5   xx:xx:xx:xx:ed:20   ESP32-C5 rev v1.0、4MB
#
DUT="${DUT:-stampc5}"
case "$DUT" in
    stampc5) _dut_def_mac="$(dut_mac ed20)"; _dut_def_chip="ESP32-C5 (revision v1.0)" ;;
    *) echo "中止: DUT は stampc5（指定=$DUT）" >&2; exit 1 ;;
esac
DUT_MAC="${DUT_MAC:-$_dut_def_mac}"
#  "Chip type:" の完全な文字列で固定文字列一致（C6 台本 fix round 1 と同じ理由:
#  "ESP32-C5" だけだと ESP32-C5 以外の将来の派生名にも部分一致しうる）。
DUT_CHIP="${DUT_CHIP:-$_dut_def_chip}"
DUT_PORT="${DUT_PORT:-/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(echo "$DUT_MAC" | tr 'a-z' 'A-Z')-if00}"
#  触れてはならない板（AC-0b）。DUT がこの一覧に入っていたら何もしない。
#  C6 台本の 9 件 + M5NanoC6（xx:xx:xx:xx:62:18、C6 の DUT。段0 の判断: C6/C5 の台本は
#  互いの DUT を FORBIDDEN に持つ）。
FORBIDDEN="$(dut_mac c260) $(dut_mac a744) $(dut_mac c894) $(dut_mac 86a8)
$(dut_mac 61b0) $(dut_mac f164) $(dut_mac 7384) $(dut_mac 5c64) $(dut_mac 4a58)
$(dut_mac 6218)"

#  ---- seam の生イメージ（bootloader/ptable/app_xip.bin）----
SEAM_BOOTLOADER="${SEAM_BOOTLOADER:-$REPO/esp/boot/seam_c5/build/bootloader/bootloader.bin}"
SEAM_PTABLE="${SEAM_PTABLE:-$REPO/esp/boot/seam_c5/build/partition_table/partition-table.bin}"
SEAM_APP="${SEAM_APP:-$REPO/build/c5-seam/xip/app_xip.bin}"
#  書込み配置（build_seam_c5_bootloader_esp32c5.sh の実測値と partitions.csv）
BOOTLOADER_OFF="${BOOTLOADER_OFF:-0x2000}"
PTABLE_OFF=0x8000
APP_OFF=0x10000
DIRECTBOOT_ERASE="${DIRECTBOOT_ERASE:-1}"
OUT="${OUT:-$REPO/build/c5-capture.log}"
CAPTURE_SEC="${CAPTURE_SEC:-90}"
MARKERS="${MARKERS:-TTSP_RESULT:|All check points passed|## Unexpected|## Assertion|## Internal|This test program is not necessary|tick prc1 #5|wifi_sta: done}"
DRYRUN="${DRYRUN:-0}"
NOFLASH="${NOFLASH:-0}"
COLD="${COLD:-0}"
ESPTOOL="${ESPTOOL:-$HOME/.arduino15/packages/m5stack/tools/esptool_py/5.2.0/esptool}"

say() { echo "[C5] $*"; }
die() { echo "" >&2; echo "中止: $*" >&2; exit 1; }

#  DRYRUN=true 等の緩い値で「点検だけのつもり」がすり抜けて焼いてしまう事故を構造で塞ぐ。
for _v_name in DRYRUN NOFLASH COLD DIRECTBOOT_ERASE; do
    eval "_v_val=\$$_v_name"
    case "$_v_val" in
        0|1) ;;
        *) die "$_v_name は 0 か 1 のみ（指定=$_v_val）" ;;
    esac
done
unset _v_name _v_val

[ "$COLD" = "1" ] && NOFLASH=1
if [ "$COLD" = "1" ] && [ "${WDT_RESET:-0}" = "1" ]; then
    die "COLD=1 と WDT_RESET=1 は併用不可（真cold の状態を壊す）"
fi

#  ---- 同定の判定（esptool flash-id の出力 1 本から 3 点を照合。fail-closed）----
#  出力例（esptool v5.2.0、2026-09-16 実測）:
#    Chip type:          ESP32-C5 (revision v1.0)
#    BASE MAC:           xx:xx:xx:xx:ed:20
#    Detected flash size: 4MB
#  戻り値 != 0 のときは理由を stderr へ。書込み側はこの関数が 0 を返さない限り
#  1 バイトも書かない。
c5_check_fingerprint() {
    local fp="$1"
    echo "$fp" | /usr/bin/grep -qiE "^BASE MAC: *$DUT_MAC *$" \
        || { echo "MAC が一致しない（期待 $DUT_MAC。別の板を掴んでいる可能性がある）" >&2; return 1; }
    #  DUT_CHIP を ERE 用にエスケープして「行全体が一致」で照合（部分一致にしない）
    local chip_re
    chip_re="$(printf '%s' "$DUT_CHIP" | sed 's/[][()\\.*^$]/\\&/g')"
    echo "$fp" | /usr/bin/grep -qE "^Chip type: +${chip_re} *$" \
        || { echo "チップが $DUT_CHIP ではない" >&2; return 1; }
    echo "$fp" | /usr/bin/grep -q "^Detected flash size: 4MB" \
        || { echo "flash サイズが 4MB ではない（--flash-size 4MB を固定しているため）" >&2; return 1; }
    return 0
}

#  ---- selftest（実機に触らない。ゲートが実際にゲートしていることの実演）----
if [ "${C5_SELFTEST:-0}" = "1" ]; then
    #  指紋の MAC は台帳から組み立てる（実値を台本に書かない。EUI-64 は ff:fe を挟んだ形）
    _bm="$DUT_MAC"; _eui="${_bm:0:8}:ff:fe:${_bm:9}"
    _bad_mac="${_bm%?}$([ "${_bm: -1}" = 1 ] && echo 2 || echo 1)"   # 末尾 1 桁だけ違う MAC
    _ok_fp="esptool v5.2.0"$'\n'"Chip type:          ESP32-C5 (revision v1.0)"$'\n'"MAC:                ${_eui}"$'\n'"BASE MAC:           ${_bm}"$'\n'"Manufacturer: 46"$'\n'"Device: 4016"$'\n'"Detected flash size: 4MB"
    _fail() { echo "selftest FAIL: $*" >&2; trap - EXIT; exit 1; }
    c5_check_fingerprint "$_ok_fp" 2>/dev/null || _fail "(1) 正しい指紋が通らない"
    c5_check_fingerprint "$(echo "$_ok_fp" | sed "s/BASE MAC: *${_bm}/BASE MAC:           ${_bad_mac}/")" 2>/dev/null && _fail "(2) MAC 1 桁違いが通る"
    c5_check_fingerprint "$(echo "$_ok_fp" | sed 's/ESP32-C5 (revision v1.0)/ESP32-C6FH4 (QFN32) (revision v0.2)/')" 2>/dev/null && _fail "(3) 別チップが通る"
    c5_check_fingerprint "$(echo "$_ok_fp" | sed 's/ESP32-C5 (revision v1.0)/ESP32-C5 (revision v1.1)/')" 2>/dev/null && _fail "(3b) 別リビジョンが通る"
    c5_check_fingerprint "$(echo "$_ok_fp" | sed 's/size: 4MB/size: 8MB/')" 2>/dev/null && _fail "(4) flash 8MB が通る"
    c5_check_fingerprint "$(echo "$_ok_fp" | /usr/bin/grep -v 'BASE MAC')" 2>/dev/null && _fail "(5) BASE MAC 行が無くても通る"
    #  (6) FORBIDDEN: NanoC6 の MAC を DUT_MAC に指定すると、esptool を呼ぶ前に止まる
    _out="$(C5_SELFTEST=0 DUT_MAC=$(dut_mac 6218) DRYRUN=1 bash "$0" 2>&1)"; _rc=$?
    [ "$_rc" -ne 0 ] || _fail "(6) FORBIDDEN の MAC で rc=0"
    echo "$_out" | /usr/bin/grep -q "禁止一覧" || _fail "(6) FORBIDDEN の理由が出ない: $_out"
    echo "$_out" | /usr/bin/grep -q "Chip type" && _fail "(6) FORBIDDEN なのに esptool が呼ばれた"
    #  (7) DRYRUN=true は拒否
    C5_SELFTEST=0 DRYRUN=true bash "$0" >/dev/null 2>&1 && _fail "(7) DRYRUN=true が通る"
    #  (8) 存在しない by-id（MAC 偽値）は esptool を呼ぶ前に止まる
    _out="$(C5_SELFTEST=0 DUT_MAC=02:00:00:00:ed:21 DRYRUN=1 bash "$0" 2>&1)"; _rc=$?
    [ "$_rc" -ne 0 ] || _fail "(8) 偽 MAC で rc=0"
    echo "$_out" | /usr/bin/grep -q "by-id が無い" || _fail "(8) 理由が by-id 不在でない: $_out"
    #  (9) BOOTLOADER_OFF が sdkconfig と食い違うと像の存在検査の直後（by-id/esptool の前）で止まる
    #      （偽 MAC を併用して by-id 不在では止まらないことも同時に確かめる: 理由の文字列で判別）
    _out="$(C5_SELFTEST=0 BOOTLOADER_OFF=0x1000 DUT_MAC=02:00:00:00:ed:21 DRYRUN=1 bash "$0" 2>&1)"; _rc=$?
    [ "$_rc" -ne 0 ] || _fail "(9) BOOTLOADER_OFF=0x1000 で rc=0"
    echo "$_out" | /usr/bin/grep -q "CONFIG_BOOTLOADER_OFFSET_IN_FLASH" || _fail "(9) 理由が sdkconfig 不一致でない: $_out"
    #  (9b) OVERRIDE=1 でも消去範囲 0x2000 以外は止まる（by-id の前）
    _out="$(C5_SELFTEST=0 BOOTLOADER_OFF=0x1000 BOOTLOADER_OFF_OVERRIDE=1 DUT_MAC=02:00:00:00:ed:21 DRYRUN=1 bash "$0" 2>&1)"; _rc=$?
    [ "$_rc" -ne 0 ] || _fail "(9b) OVERRIDE=1 かつ 0x1000 で rc=0"
    echo "$_out" | /usr/bin/grep -q "消去範囲" || _fail "(9b) 理由が消去範囲でない: $_out"
    #  (10) MAC の形が壊れていると FORBIDDEN/像/by-id より前で止まる
    _out="$(C5_SELFTEST=0 DUT_MAC=02:00:00:00:ed DRYRUN=1 bash "$0" 2>&1)"; _rc=$?
    [ "$_rc" -ne 0 ] || _fail "(10) 5 オクテットの MAC で rc=0"
    echo "$_out" | /usr/bin/grep -q "形が MAC でない" || _fail "(10) 理由が MAC の形でない: $_out"
    echo "c5 gate selftest PASS: (1) 正指紋 OK (2) MAC 1 桁違い NG (3) 別チップ/別 rev NG (4) 8MB NG (5) BASE MAC 行欠落 NG (6) FORBIDDEN(NanoC6) は esptool 前に NG (7) DRYRUN=true NG (8) 偽 MAC は by-id 不在で NG (9) BOOTLOADER_OFF が sdkconfig と不一致で NG (9b) OVERRIDE でも消去範囲 0x2000 以外は NG (10) MAC の形が壊れていれば NG"
    trap - EXIT; exit 0
fi

# ---------------------------------------------------------------- 0. 点検
#  DUT_MAC の形（xx:xx:xx:xx:xx:xx）と禁止一覧（打ち間違いを構造で止める）。
#  ハードウェアへ問い合わせない、DUT_MAC 文字列だけの照合なので COLD でも実施する。
#  fix round 1（finding 3）: 像の存在検査より**前**に置く（像が無いときに selftest の
#  理由が「像が無い」にすり替わらないように。どちらも実機には触れない）。
lc_mac="$(echo "$DUT_MAC" | tr 'A-Z' 'a-z')"
echo "$lc_mac" | /usr/bin/grep -qE '^[0-9a-f]{2}(:[0-9a-f]{2}){5}$' \
    || die "DUT_MAC の形が MAC でない: $DUT_MAC"
for m in $FORBIDDEN; do
    [ "$lc_mac" = "$m" ] && die "DUT_MAC が禁止一覧の板と一致する: $DUT_MAC"
done

if [ "$COLD" != "1" ]; then
    for f in "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP"; do
        [ -f "$f" ] || die "seam のイメージが無い: $f"
    done
    #  fix round 1（finding 1）: BOOTLOADER_OFF を bootloader ビルドの sdkconfig
    #  （CONFIG_BOOTLOADER_OFFSET_IN_FLASH、build_seam_c5_bootloader_esp32c5.sh が表示する
    #  値そのもの）と照合する。手で写した値がずれていても焼く前に止まる。
    SEAM_SDKCONFIG="${SEAM_SDKCONFIG:-$REPO/esp/boot/seam_c5/sdkconfig}"
    if [ "${BOOTLOADER_OFF_OVERRIDE:-0}" != "1" ]; then
        [ -f "$SEAM_SDKCONFIG" ] || die "bootloader の sdkconfig が無い（BOOTLOADER_OFF を照合できない）: $SEAM_SDKCONFIG"
        _cfg_off="$(/usr/bin/grep -E '^CONFIG_BOOTLOADER_OFFSET_IN_FLASH=' "$SEAM_SDKCONFIG" | cut -d= -f2)"
        [ -n "$_cfg_off" ] || die "sdkconfig に CONFIG_BOOTLOADER_OFFSET_IN_FLASH が無い: $SEAM_SDKCONFIG"
        [ "$((BOOTLOADER_OFF))" -eq "$((_cfg_off))" ] \
            || die "BOOTLOADER_OFF=$BOOTLOADER_OFF が sdkconfig の CONFIG_BOOTLOADER_OFFSET_IN_FLASH=$_cfg_off と一致しない（BOOTLOADER_OFF_OVERRIDE=1 で迂回可）"
    fi
    #  消去範囲は「0x0 から bootloader の手前まで」= BOOTLOADER_OFF バイト。C5 の既定
    #  0x2000（2 セクタ）以外は想定外なので中止する（消し過ぎ = bootloader を消す、
    #  消し忘れ = Direct Boot magic が残る、の両方を構造で塞ぐ）。
    ERASE_LEN="$BOOTLOADER_OFF"
    [ "$((ERASE_LEN))" -eq $((0x2000)) ] \
        || die "消去範囲 0x0-$(printf '0x%X' $((ERASE_LEN - 1))) が想定（0x0-0x1FFF）と違う（BOOTLOADER_OFF=$BOOTLOADER_OFF）"
fi
[ -e "$DUT_PORT" ] || die "DUT の by-id が無い: $DUT_PORT"

#  esp_idf_monitor 用 python（C6 と同じ選び方、sort -V）
PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)"
[ -n "$PY" ] || PY="$(ls -d "$HOME"/.espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)"
[ -n "$PY" ] || die "esp_idf_monitor 用 python が無い"

if [ "$COLD" = "1" ]; then
    say "COLD=1: esptool を一切呼ばない（真cold のリセットを上書きしないため = NORESET 経路）"
    say "  DUT=$DUT  期待 MAC=$DUT_MAC（by-id 導出のみ、実機問い合わせ無し）  port=$DUT_PORT"
    if [ "$DRYRUN" = "1" ]; then say "DRYRUN=1 のため、ここで終了（何もしていない）"; exit 0; fi
else
    [ -x "$ESPTOOL" ] || die "esptool が無い: $ESPTOOL"

    # ------------------------------------------------- 1. 指紋（焼く前、read-only）
    say "==== 1. 焼く前の同定（read-only、$("$ESPTOOL" version 2>/dev/null | head -1)）===="
    say "  DUT=$DUT  期待 MAC=$DUT_MAC  chip=$DUT_CHIP  port=$DUT_PORT"
    #  DRYRUN は終わりに hard-reset で板をアプリへ戻す（download mode に置き去りにしない）。
    #  本番は no-reset で download mode のまま 2. の erase/write へ続ける（リセット回数を
    #  増やさない）。
    if [ "$DRYRUN" = "1" ]; then _after=hard-reset; else _after=no-reset; fi
    FP="$("$ESPTOOL" --chip esp32c5 --port "$DUT_PORT" --no-stub --after "$_after" flash-id 2>&1)" \
        || die "flash-id に失敗（DUT が応答しない）
$FP"
    echo "$FP" | /usr/bin/grep -E "Chip type|Crystal|MAC:|Manufacturer|Device:|Detected flash size" | sed 's/^/    /'

    #  重要: 同定は fail-closed。ここを通らない限り 1 バイトも書かない。
    c5_check_fingerprint "$FP" || die "同定が一致しない。書込みを中止した"
    say "MAC OK: $DUT_MAC / $DUT_CHIP / 4MB"

    if [ "$DRYRUN" = "1" ]; then
        say "DRYRUN=1: 本番ならこの後、次を行う（何も焼いていない）:"
        [ "$DIRECTBOOT_ERASE" = "1" ] && say "  erase-region 0x0 $ERASE_LEN            （Direct Boot magic の消去。bootloader の手前 2 セクタ）"
        say "  write-flash $BOOTLOADER_OFF $(basename "$SEAM_BOOTLOADER") / $PTABLE_OFF $(basename "$SEAM_PTABLE") / $APP_OFF $(basename "$SEAM_APP")"
        say "  read-flash 0x0 $ERASE_LEN -> 全 0xFF の確認（消去の裏取り）"
        sha256sum "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP" | sed 's/^/    /'
        say "DRYRUN=1 のため、ここで終了（板は hard-reset でアプリへ戻した）"
        exit 0
    fi
fi

# ---------------------------------------------------------------- 2. 書込み
if [ "$NOFLASH" != "1" ]; then
    FL="$REPO/build/c5-flash.log"
    : > "$FL"
    say "==== 2. 書込み（erase 0x0-$(printf '0x%X' $((ERASE_LEN - 1))) / bootloader $BOOTLOADER_OFF / ptable $PTABLE_OFF / app $APP_OFF）===="
    say "  seam: $(basename "$SEAM_BOOTLOADER") / $(basename "$SEAM_PTABLE") / $(basename "$SEAM_APP")"
    sha256sum "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP" | sed 's/^/    /'
    #  1. で --after no-reset にしたので ROM download mode のまま。以降は --before no-reset で
    #  つなぐ（実測（run1、esptool v5.2.0）: 各呼出しが "Uploading stub flasher..." を
    #  出して stub を載せ直すが、リセットは挟まれず 3 手とも rc=0。チップのリセットは
    #  1. の flash-id と 2c. の --after hard-reset、3. のモニタ open の 3 回）。
    if [ "$DIRECTBOOT_ERASE" = "1" ]; then
        say "  2a. erase-region 0x0 $ERASE_LEN（Direct Boot magic の消去）"
        "$ESPTOOL" --chip esp32c5 --port "$DUT_PORT" --baud 460800 \
              --before no-reset --after no-reset erase-region 0x0 "$ERASE_LEN" >>"$FL" 2>&1
        RC=$?
        [ "$RC" -eq 0 ] || { tail -20 "$FL" | sed 's/^/    /' >&2; die "erase-region が失敗（rc=$RC、$FL）"; }
    fi
    say "  2b. write-flash"
    "$ESPTOOL" --chip esp32c5 --port "$DUT_PORT" --baud 460800 \
          --before no-reset --after no-reset write-flash \
          --flash-mode dio --flash-size 4MB --flash-freq 80m \
          "$BOOTLOADER_OFF" "$SEAM_BOOTLOADER" \
          "$PTABLE_OFF" "$SEAM_PTABLE" \
          "$APP_OFF" "$SEAM_APP" >>"$FL" 2>&1
    RC=$?
    [ "$RC" -eq 0 ] || { tail -30 "$FL" | sed 's/^/    /' >&2; die "write-flash が失敗（rc=$RC、$FL）"; }
    N="$(/usr/bin/grep -c "Hash of data verified" "$FL")"
    [ "$N" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $N）= 書込みが健全でない（$FL）"
    #  2c. 消去の裏取り: 0x0-(ERASE_LEN-1) を読み戻して全 0xFF（= Direct Boot magic が無い）。
    #  最後の呼出しなので --after hard-reset で板を起こす（3. のモニタ open で再度リセット）。
    RB="$REPO/build/c5-sector0.bin"
    "$ESPTOOL" --chip esp32c5 --port "$DUT_PORT" --baud 460800 \
          --before no-reset --after hard-reset read-flash 0x0 "$ERASE_LEN" "$RB" >>"$FL" 2>&1
    RC=$?
    [ "$RC" -eq 0 ] || { tail -20 "$FL" | sed 's/^/    /' >&2; die "read-flash 0x0 $ERASE_LEN が失敗（rc=$RC、$FL）"; }
    NONFF="$(tr -d '\377' < "$RB" | wc -c)"
    HEAD16="$(od -An -tx1 -N16 "$RB" | tr -s ' ')"
    if [ "$DIRECTBOOT_ERASE" = "1" ]; then
        [ "$NONFF" -eq 0 ] || die "0x0-0x1FFF に 0xFF 以外が $NONFF バイト残っている（先頭 16B:$HEAD16）= Direct Boot magic が消えていない可能性"
        say "書込み OK（Hash of data verified x$N、0x0-0x1FFF は全 0xFF、先頭 16B:$HEAD16）"
    else
        say "書込み OK（Hash of data verified x$N。DIRECTBOOT_ERASE=0: 0x0-0x1FFF の非 0xFF は $NONFF バイト、先頭 16B:$HEAD16）"
    fi
fi

# ---------------------------------------------------------------- 3. 採取
say "==== 3. 採取（最大 ${CAPTURE_SEC}s、マーカーで早期終了）===="
mkdir -p "$(dirname "$OUT")"
: > "$OUT"
#  esp-idf-monitor は起動時にチップをリセットし、USB 再列挙にも追従する（C6 と同じ）。
if [ "${WDT_RESET:-0}" = "1" ]; then
    say "  WDT_RESET=1: esptool --after watchdog-reset で起こす（周期出力するアプリ前提）"
    "$ESPTOOL" --chip esp32c5 --port "$DUT_PORT" \
          --before default-reset --after watchdog-reset flash-id \
          >"$REPO/build/c5-wdtreset.log" 2>&1 \
        || die "watchdog-reset に失敗（build/c5-wdtreset.log）"
fi
_mon_opt=""
[ "${WDT_RESET:-0}" = "1" ] && _mon_opt="--no-reset"
#  COLD=1（NORESET 経路）: 真cold のリセット状態を台本側の open で上書きしない。
[ "$COLD" = "1" ] && _mon_opt="--no-reset"
_t0="$(date +%s.%N)"
( script -qfc "$PY -m esp_idf_monitor $_mon_opt --port $DUT_PORT" /dev/null ) > "$OUT" 2>&1 &
SPID=$!
for ((i=0; i<CAPTURE_SEC; i++)); do
    sleep 1
    if /usr/bin/grep -qaE "$MARKERS" "$OUT" 2>/dev/null; then break; fi
    kill -0 "$SPID" 2>/dev/null || break
done
kill "$SPID" 2>/dev/null
#  本 DUT の $DUT_PORT を含む monitor だけを止める（他の DUT のものを殺さない）。
pkill -f "esp_idf_monitor.*${DUT_PORT}" 2>/dev/null
pkill -f "idf_monitor.*${DUT_PORT}"     2>/dev/null
sleep 1
_t1="$(date +%s.%N)"

#  ANSI と NUL を落として読める形にする（判定は呼び出し側が行う）
sed -i 's/\x1b\[[0-9;]*m//g' "$OUT" 2>/dev/null
say "採取 $( wc -l < "$OUT" ) 行 -> $OUT（open->終了 $(echo "$_t1 - $_t0" | bc) s）"

#  像の同定を採取物の隣に残す（<OUT の .log を除いた名前>.sha.txt）
SHA_OUT="${OUT%.log}.sha.txt"
{
    echo "# $(date '+%F %T')  COLD=$COLD NOFLASH=$NOFLASH DIRECTBOOT_ERASE=$DIRECTBOOT_ERASE  DUT=$DUT"
    if [ "$NOFLASH" != "1" ]; then
        echo "# written by this run (erase 0x0-0x1FFF / bootloader $BOOTLOADER_OFF / ptable $PTABLE_OFF / app $APP_OFF):"
        sha256sum "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP"
    else
        echo "# NOT written by this run (NOFLASH=$NOFLASH COLD=$COLD). Flash holds whatever the previous flashing run wrote."
        if [ -f "$SEAM_APP" ]; then
            echo "# SEAM_APP on disk at capture time (informational only):"
            sha256sum "$SEAM_APP"
        else
            echo "# SEAM_APP not on disk: $SEAM_APP"
        fi
    fi
} > "$SHA_OUT"
say "像の sha256 -> $SHA_OUT"
exit 0
