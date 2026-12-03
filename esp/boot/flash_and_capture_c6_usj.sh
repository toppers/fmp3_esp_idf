#!/bin/bash
#
#  M5NanoC6 へ seam のイメージ(bootloader/ptable/app_xip.bin)を焼いて、
#  USB-Serial/JTAG コンソールを採取する。
#  ==========================================================================
#  ESP32-C6 段2（2026-09-14）。判定基準: 非公開作業記録/20260913-c6-stage2/AC.md
#
#  esp/boot/flash_and_capture_p4_usj.sh（S3 seam の姉妹台本の C6 版）を写して
#  作った。P4 との違い（brief 記載どおり）:
#    - DUT は nanoc6 のみ（board が 1 種類しかないので選択肢を作らない）
#    - bootloader オフセットは 0x0（P4 は 0x2000。
#      esp-idf/components/bootloader/Kconfig.projbuild:12 の既定）
#    - flash は 4MB（P4 は 16MB）
#    - SEAM=1 固定。方式(a)（IDF プロジェクトを idf.py flash する経路）は
#      本台本には存在しない（C6 段2 は seam 一本のため、分岐を残すと
#      使われない経路が腐って安全側の検査が抜け落ちる）
#
#  C6 も内蔵 USB-Serial/JTAG が書込みとコンソールを兼ねる（P4 と同じ）ので、
#  書込みポートと採取ポートは同一。
#
#  使い方:
#    bash esp/boot/flash_and_capture_c6_usj.sh
#  主な環境変数:
#    SEAM_BOOTLOADER/SEAM_PTABLE/SEAM_APP  既定パスの上書き（下記参照）
#    OUT          採取ログの出力先（既定 build/c6-capture.log）
#    CAPTURE_SEC  採取の最大秒数（既定 90）
#    MARKERS      これが出たら早期終了する ERE（既定は TTSP/例外の各マーカー
#                 ＋ 5 回目の周期 tick "tick prc1 #5"）
#    DRYRUN=1     焼かずに点検だけ（esptool flash_id の read-only 照合のみ）
#    NOFLASH=1    焼かずに採取だけ（既に焼いてある物を見る）
#    WDT_RESET=1  採取の前に esptool の watchdog_reset で起こし、モニタ側は
#                 --no-reset で開く（P4 v-2 と同じ理由付け。ダウンロード
#                 モードに落ちる板で使う）
#    COLD=1       段6（真cold）専用。esptool を一切呼ばない。電源断/投入は
#                 台本の外（人手または uhubctl）で行い、本台本は by-id の
#                 ポートを --no-reset で開いて CAPTURE_SEC の間だけ聴く。
#                 esptool による reset（flash_id の --before default_reset
#                 相当）が「真の cold boot」を上書きしてしまうのを避けるため、
#                 識別ステップ（1. 焼く前の同定）も含めて丸ごと省く。
#                 COLD=1 は暗黙に NOFLASH=1 を強制する（cold 採取は焼かない）。
#                 DUT_PORT 自体は DUT_MAC から by-id 名を導出するので、
#                 FORBIDDEN 照合（ハードウェア問い合わせ無し）は COLD でも働く。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"; cd "$REPO" || exit 1

#  採取ログの伏字化（fail-closed。他の採取台本と同じ作法）。
#  C6 は Wi-Fi/BT を持つので秘密が焼かれる経路が将来できうるが、段2 の
#  hello/tick 採取では creds 経路は無い。それでも「この台本だけ検査を
#  外した」という例外は作らない。
. "$REPO/esp/boot/redact_on_exit.sh" || exit 1
#  段4 Task 6（2026-09-14）: 相手局（AP）の MAC を伏せる第 2 段。
#
#  なぜ要るか: redact_secrets.sh の針は creds の WIFI_STA_BSSID から作るが、
#  2026-08-13 以降この値は空（新 AP は BSSID 固定を使わない）なので、AP の
#  BSSID は**検査器の射程外**である。実際、live creds の初回採取
#  （logs/task6-live-flash1.log）で Wi-Fi blob が
#    "CCMP mgmt frame from xx:xx:xx:xx:xx:xx used non-zero reserved bit"（平文 MAC）
#    "<ba-add>... TAHI:0x...., TALO:0x........"（同じ MAC の 16 進 2 語分割）
#  を出し、--check-repo は rc=0 のまま通した。BSSID は測位 DB で物理位置が
#  引けるので、この台本（C6 専用）で AP 側 MAC を構造的に伏せる。
#
#  作法は redact_secrets.sh と同じ: 変換器（sed 正規表現）と検査器（正規化 +
#  固定文字列 grep）を別実装にし、EXIT で redact_on_exit の**前**に走らせる。
#  検査器が残存を見つけたら .UNREDACTED へ隔離して非 0 で終える（fail-closed）。
#  DUT 自身の MAC（$DUT_MAC。本台本に平文で書いてある公開値、by-id 行の同定に要る）
#  だけは残す。C6_MASK_SELFTEST=1 で fixture による positive control を実演する。
#  Round 2（レビュー是正）: 検査器は pipefail 相当（前段の tr/sed が落ちたら
#  空 = 残存扱い）、selftest は失敗枝（隔離・非 0・exit 93）を実際に実行する、
#  対象は redact_on_exit と同じ集合（$OUT + OUTDIR 配下の *.log/*.txt。*.log.gz は
#  sed で書けないので対象外 = redact_secrets.sh 側だけ）、DUT_MAC 未設定でも動く
#  （早期 exit で trap が先に走る場合。退避無しで全 MAC 形を伏せる）。
#  本台本が他に書くのは build/c6-flash.log と build/c6-wdtreset.log（esptool の出力、
#  DUT 自身の MAC しか含まない。どちらのガードの対象でもない）。
_c6_peer_re='[0-9a-f][0-9a-f](:[0-9a-f][0-9a-f]){5}|ta(hi|lo):0x[0-9a-f]'
#  検査器（変換器とは別実装）: 小文字化して DUT MAC を消した上で MAC 形か
#  TAHI/TALO の 16 進が残る行数を出す。前段が失敗したら空を出す（呼び手は
#  空を「残存」と読む = fail-closed）。grep -c の exit 1（0 件）は失敗ではない。
c6_peer_ids_count() {
    local f="$1" dut_lc out
    dut_lc="$(echo "${DUT_MAC:-}" | tr 'A-Z' 'a-z')"
    #  pipefail は終了コードにしか効かない（前段が落ちても grep は空入力に 0 を
    #  印字する）ので、出力は一旦受けて、パイプラインが非 0 なら何も出さない。
    out="$( set -o pipefail
            tr 'A-Z' 'a-z' < "$f" | sed "s/${dut_lc:-__none__}//g" \
              | { /usr/bin/grep -acE "$_c6_peer_re" || [ $? -eq 1 ]; } )" || return 1
    printf '%s\n' "$out"
}
#  検査 + 隔離（fail-closed）。残存があれば .UNREDACTED へ改名して 1 を返す。
c6_mask_check() {
    local f="$1" n
    n="$(c6_peer_ids_count "$f")" || n=""
    case "$n" in ''|*[!0-9]*) n="?" ;; esac
    if [ "$n" = "?" ] || [ "$n" -ne 0 ]; then
        echo "## c6_mask_peer_ids: 相手局 MAC の残存 $n 行（$f）。.UNREDACTED へ隔離。commit しないこと" >&2
        mv -f -- "$f" "$f.UNREDACTED"
        return 1
    fi
    return 0
}
c6_mask_peer_ids() {
    local f="$1"
    [ -f "$f" ] || return 0
    local dut_lc dut_uc
    dut_lc="$(echo "${DUT_MAC:-}" | tr 'A-Z' 'a-z')"
    dut_uc="$(echo "${DUT_MAC:-}" | tr 'a-z' 'A-Z')"
    #  変換器: DUT MAC を一旦退避 -> MAC 形と TAHI/TALO を伏字 -> DUT MAC を戻す。
    sed -i -E \
        -e "s/${dut_lc:-__none__}/__C6_DUT_MAC_LC__/g" -e "s/${dut_uc:-__none__}/__C6_DUT_MAC_UC__/g" \
        -e 's/[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}/<PEER-MAC>/g' \
        -e 's/TAHI:0x[0-9A-Fa-f]+/TAHI:<PEER-MAC>/gI' -e 's/TALO:0x[0-9A-Fa-f]+/TALO:<PEER-MAC>/gI' \
        -e "s/__C6_DUT_MAC_LC__/${dut_lc:-}/g" -e "s/__C6_DUT_MAC_UC__/${dut_uc:-}/g" "$f" || return 1
    c6_mask_check "$f"
}
c6_mask_on_exit() {
    local rc0=$? f bad=0
    local -a files=()
    local target_file="${REDACT_ON_EXIT_FILE:-${OUT:-}}"
    local target_dir="${REDACT_ON_EXIT_DIR:-${OUTDIR:-}}"
    [ -n "$target_file" ] && [ -f "$target_file" ] && files+=("$target_file")
    if [ -n "$target_dir" ] && [ -d "$target_dir" ]; then
        while IFS= read -r -d '' f; do files+=("$f"); done < <(
            find "$target_dir" -type f \( -name '*.log' -o -name '*.txt' \) -print0)
    fi
    for f in "${files[@]}"; do
        c6_mask_peer_ids "$f" || bad=1
    done
    if [ "$bad" -ne 0 ]; then
        [ "$rc0" -ne 0 ] && exit $rc0
        exit 93
    fi
    return $rc0
}
if [ "${C6_MASK_SELFTEST:-0}" = "1" ]; then
    #  positive control（実機には触らない）:
    #   (1) 検査器が未伏字の fixture で残存 2 行を数える
    #   (2) c6_mask_check（隔離枝）が非 0 を返し、fixture を .UNREDACTED へ改名する
    #   (3) 変換器が書けないとき c6_mask_on_exit が exit 93 になる（サブシェル）
    #   (4) 変換後は残存 0、DUT MAC は保持、伏字 3 箇所
    #   (5) DUT_MAC 未設定でも変換器/検査器が動く（DUT MAC も伏せる側に倒れる）
    #   (6) 検査器の前段が失敗したら count は空（0 ではない）= 残存扱い
    DUT_MAC="${DUT_MAC:-$(dut_mac 6218)}"
    _sd="$(mktemp -d)"; _st="$_sd/fixture.log"
    _fix() { printf 'port _%s-if00\nCCMP mgmt frame from 12:34:56:ab:cd:ef used\n<ba-add> TAHI:0xabcd, TALO:0x12345678, x\n' \
                 "$(echo "$DUT_MAC" | tr 'a-z' 'A-Z')" > "$_st"; }
    _fail() { echo "selftest FAIL: $*" >&2; rm -rf "$_sd"; trap - EXIT; exit 1; }
    _fix
    _pre="$(c6_peer_ids_count "$_st")" || _fail "(1) 検査器が非 0 で終わった"
    [ "$_pre" = "2" ] || _fail "(1) 伏字前の残存が 2 行でない（$_pre）"
    c6_mask_check "$_st" 2>/dev/null && _fail "(2) 隔離枝が非 0 を返さない"
    [ ! -e "$_st" ] && [ -f "$_st.UNREDACTED" ] || _fail "(2) .UNREDACTED へ改名されていない"
    mv -f -- "$_st.UNREDACTED" "$_st"
    #  (3) は変換器が書けない状況（書込み不可のディレクトリ = sed -i が失敗）で
    #  on_exit が exit 93 になることを見る。変換器と検査器は同じ型を見るので、
    #  「変換後にだけ残る」fixture は作れない（作れたらそれは欠陥）。
    _ro="$_sd/ro"; mkdir -p "$_ro"; cp -f "$_st" "$_ro/fixture.log"; chmod 555 "$_ro"
    ( OUT="$_ro/fixture.log"; c6_mask_on_exit 2>/dev/null ); _rc=$?
    chmod 755 "$_ro"
    [ "$_rc" -eq 93 ] || _fail "(3) c6_mask_on_exit の rc が 93 でない（$_rc）"
    c6_mask_peer_ids "$_st" || _fail "(4) 変換後に残存"
    /usr/bin/grep -qF "$(echo "$DUT_MAC" | tr 'a-z' 'A-Z')-if00" "$_st" || _fail "(4) DUT MAC が消えた"
    [ "$(/usr/bin/grep -o '<PEER-MAC>' "$_st" | wc -l)" -eq 3 ] || _fail "(4) 伏字が 3 箇所でない"
    _fix; ( unset DUT_MAC; c6_mask_peer_ids "$_st" ) || _fail "(5) DUT_MAC 未設定で失敗"
    [ "$(/usr/bin/grep -o '<PEER-MAC>' "$_st" | wc -l)" -eq 4 ] || _fail "(5) DUT_MAC 未設定時に 4 箇所伏せていない"
    #  (6) 検査器の前段（tr）が失敗すると count は空になり（0 ではない）、
    #  c6_mask_check はそれを残存として扱う（pipefail の実演）。
    _n="$(c6_peer_ids_count "$_sd/missing.log" 2>/dev/null)" && _fail "(6) 前段失敗で count が非 0 で終わらない"
    [ -z "$_n" ] || _fail "(6) 前段失敗で count が空でない（$_n）"
    echo "c6_mask_peer_ids selftest PASS: (1) 残存 2 行 (2) 隔離枝 rc!=0 + .UNREDACTED (3) 変換器失敗で on_exit rc=93 (4) 変換後 残存 0 / DUT MAC 保持 / 伏字 3 (5) DUT_MAC 未設定でも動く（伏字 4） (6) 前段失敗は count 空 = 残存扱い"
    rm -rf "$_sd"; trap - EXIT; exit 0
fi
trap 'c6_mask_on_exit; redact_on_exit' EXIT

#  ---- 対象の板（ここを間違えたら他人の板を壊す。既定値は決め打ちにする）----
#
#  段2（2026-09-14）: C6 のボードは 1 枚のみ（M5NanoC6）。将来 2 枚目が
#  増えたら P4 と同じ case 分岐にする。
#    DUT=nanoc6（既定、唯一）  M5NanoC6   xx:xx:xx:xx:62:18
#
DUT="${DUT:-nanoc6}"
case "$DUT" in
    nanoc6) _dut_def_mac="$(dut_mac 6218)"; _dut_def_chip="ESP32-C6FH4 (QFN32)" ;;
    *) echo "中止: DUT は nanoc6（指定=$DUT）" >&2; exit 1 ;;
esac
DUT_MAC="${DUT_MAC:-$_dut_def_mac}"
#  レビュー指摘（fix round 1）: "Chip is ESP32-C6" だけの照合だと ESP32-C61 等の
#  別チップも部分一致してしまう。実測した完全な chip 文字列で照合する。
DUT_CHIP="${DUT_CHIP:-$_dut_def_chip}"
DUT_PORT="${DUT_PORT:-/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(echo "$DUT_MAC" | tr 'a-z' 'A-Z')-if00}"
#  触れてはならない板（AC-0）。DUT がこの一覧に入っていたら何もしない。
#
#  P4 台本の 9 件をそのまま引き継ぐ。この 9 件には既存 C6 devkit
#  （asp3 用の板、M5NanoC6 ではない）`xx:xx:xx:xx:61:b0` が既に含まれている
#  （global-constraints が言う「P4 台本の 9 件 ＋ 既存 C6 devkit」は、
#  実際には後者が前者に包含されていた＝追加不要）。
FORBIDDEN="$(dut_mac c260) $(dut_mac a744) $(dut_mac c894) $(dut_mac 86a8)
$(dut_mac 61b0) $(dut_mac f164) $(dut_mac 7384) $(dut_mac 5c64) $(dut_mac 4a58)"

#  ---- seam の生イメージ（bootloader/ptable/app_xip.bin）----
#  Task 2/3 の出力を既定とする。SEAM=1 固定（IDF プロジェクト経路は無い）。
SEAM_BOOTLOADER="${SEAM_BOOTLOADER:-$REPO/esp/boot/seam_c6/build/bootloader/bootloader.bin}"
SEAM_PTABLE="${SEAM_PTABLE:-$REPO/esp/boot/seam_c6/build/partition_table/partition-table.bin}"
SEAM_APP="${SEAM_APP:-$REPO/build/c6-seam/xip/app_xip.bin}"
OUT="${OUT:-$REPO/build/c6-capture.log}"
CAPTURE_SEC="${CAPTURE_SEC:-90}"
MARKERS="${MARKERS:-TTSP_RESULT:|All check points passed|## Unexpected|## Assertion|## Internal|This test program is not necessary|tick prc1 #5}"
DRYRUN="${DRYRUN:-0}"
NOFLASH="${NOFLASH:-0}"
COLD="${COLD:-0}"

say() { echo "[C6] $*"; }
die() { echo "" >&2; echo "中止: $*" >&2; exit 1; }

#  レビュー指摘（fix round 1、cheap hardening b）: DRYRUN=true 等の緩い値で
#  「点検だけのつもり」がすり抜けて焼いてしまう事故を構造で塞ぐ。
for _v_name in DRYRUN NOFLASH COLD; do
    eval "_v_val=\$$_v_name"
    case "$_v_val" in
        0|1) ;;
        *) die "$_v_name は 0 か 1 のみ（指定=$_v_val）" ;;
    esac
done
unset _v_name _v_val

[ "$COLD" = "1" ] && NOFLASH=1
#  レビュー指摘（fix round 1、cheap hardening a）: COLD=1 は「台本の外で
#  電源断/投入した真cold の状態を、台本側の reset で壊さない」ためのモード。
#  WDT_RESET=1 は esptool の watchdog_reset で明示的にチップを起こす操作なので、
#  両立すると COLD の前提（真cold の状態を保つ）が壊れる。併用は拒否する。
if [ "$COLD" = "1" ] && [ "${WDT_RESET:-0}" = "1" ]; then
    die "COLD=1 と WDT_RESET=1 は併用不可（真cold の状態を壊す）"
fi

# ---------------------------------------------------------------- 0. 点検
if [ "$COLD" != "1" ]; then
    for f in "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP"; do
        [ -f "$f" ] || die "seam のイメージが無い: $f"
    done
fi
[ -e "$DUT_PORT" ] || die "DUT の by-id が無い: $DUT_PORT"

#  DUT が禁止一覧に入っていないこと（打ち間違いを構造で止める）。
#  ハードウェアへ問い合わせない、DUT_MAC 文字列だけの照合なので COLD でも実施する。
lc_mac="$(echo "$DUT_MAC" | tr 'A-Z' 'a-z')"
for m in $FORBIDDEN; do
    [ "$lc_mac" = "$m" ] && die "DUT_MAC が禁止一覧の板と一致する: $DUT_MAC"
done

if [ "$COLD" = "1" ]; then
    say "COLD=1: esptool を一切呼ばない（真cold のリセットを上書きしないため）"
    say "  DUT=$DUT  期待 MAC=$DUT_MAC（by-id 導出のみ、実機問い合わせ無し）  port=$DUT_PORT"
    if [ "$DRYRUN" = "1" ]; then say "DRYRUN=1 のため、ここで終了（何もしていない）"; exit 0; fi
else
    #  段4 fix wave 1 (F2): 辞書順 sort だと py3.9 > py3.12（文字列比較で "9">"1"）
    #  になり、複数 py3.x_env が共存すると意図せず古い env を選んでしまう。
    #  sort -V（バージョン順）にする。このマシンは idf5.5_py3.12_env のみの
    #  ため選択結果は before/after で不変（記録は fixwave-1-report.md）。
    PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)"
    [ -n "$PY" ] || PY="$(ls -d "$HOME"/.espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)"
    [ -n "$PY" ] || die "esptool 用 python が無い"

    # ------------------------------------------------- 1. 指紋（焼く前、read-only）
    say "==== 1. 焼く前の同定（read-only）===="
    say "  DUT=$DUT  期待 MAC=$DUT_MAC  port=$DUT_PORT"
    FP="$("$PY" -m esptool --chip esp32c6 --port "$DUT_PORT" --no-stub --after no_reset flash_id 2>&1)" \
        || die "flash_id に失敗（DUT が応答しない）
$FP"
    echo "$FP" | /usr/bin/grep -iE "Chip is|MAC:|Manufacturer|Device:|Detected flash size|Crystal" | sed 's/^/    /'

    #  重要: MAC 照合は fail-closed。ここを通らない限り 1 バイトも書かない。
    echo "$FP" | /usr/bin/grep -qi "MAC: *$DUT_MAC" \
        || die "MAC が一致しない。書込みを中止した
  期待 $DUT_MAC（別の板を掴んでいる可能性がある）"
    #  レビュー指摘（fix round 1、important 1）: "Chip is ESP32-C6" だけでは
    #  ESP32-C61 等の別チップ名にも部分一致するため、実測した完全な文字列
    #  （$DUT_CHIP、既定 "ESP32-C6FH4 (QFN32)"）を固定文字列 (-F) で照合する。
    echo "$FP" | /usr/bin/grep -qF "Chip is $DUT_CHIP" \
        || die "チップが $DUT_CHIP ではない。書込みを中止した"
    #  レビュー指摘（fix round 1、cheap hardening c）: flash サイズも
    #  --flash_size 4MB を固定しているため、実機と食い違えば書込み配置が
    #  壊れる。事前に read-only で確かめて食い違えば中止する。
    echo "$FP" | /usr/bin/grep -q "Detected flash size: 4MB" \
        || die "flash サイズが 4MB ではない（--flash_size 4MB を固定しているため中止）"
    say "MAC OK: $DUT_MAC / $DUT_CHIP"

    if [ "$DRYRUN" = "1" ]; then say "DRYRUN=1 のため、ここで終了（何も焼いていない）"; exit 0; fi
fi

# ---------------------------------------------------------------- 2. 書込み
if [ "$NOFLASH" != "1" ]; then
    say "==== 2. 書込み（bootloader 0x0 / ptable 0x8000 / app 0x10000）===="
    FL="$REPO/build/c6-flash.log"
    say "  seam: $(basename "$SEAM_BOOTLOADER") / $(basename "$SEAM_PTABLE") / $(basename "$SEAM_APP")"
    sha256sum "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP" | sed 's/^/    /'
    "$PY" -m esptool --chip esp32c6 --port "$DUT_PORT" --baud 460800 \
          --before default_reset --after hard_reset write_flash \
          --flash_mode dio --flash_size 4MB --flash_freq 80m \
          0x0 "$SEAM_BOOTLOADER" \
          0x8000 "$SEAM_PTABLE" \
          0x10000 "$SEAM_APP" >"$FL" 2>&1
    RC=$?
    [ "$RC" -eq 0 ] || { tail -30 "$FL" | sed 's/^/    /' >&2; die "flash が失敗（rc=$RC、$FL）"; }
    N="$(/usr/bin/grep -c "Hash of data verified" "$FL")"
    [ "$N" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $N）＝書込みが健全でない（$FL）"
    say "書込み OK（Hash of data verified x$N）"
fi

# ---------------------------------------------------------------- 3. 採取
say "==== 3. 採取（最大 ${CAPTURE_SEC}s、マーカーで早期終了）===="
mkdir -p "$(dirname "$OUT")"
: > "$OUT"
#  esp-idf-monitor は起動時にチップをリセットし、USB 再列挙にも追従する。
#  C6 も USB-Serial/JTAG が書込みとコンソールを兼ねるため、自前 pyserial で
#  開くと リセットで USB が切れて取りこぼす（P4 と同じ理由）。
if [ "${WDT_RESET:-0}" = "1" ]; then
    #  RTC WDT で起こしてから、モニタ側は**リセットせずに**開く（上のコメント参照）。
    #  ここで起こしてから接続するまでに数百 ms かかるので、**アプリ側は
    #  周期的に出力する**（1回きりの出力は取り逃がす）ことを前提にする。
    #  （esp/boot/flash_and_capture_p4_usj.sh の同ブロックのコメントを踏襲）
    say "  WDT_RESET=1: esptool --after watchdog_reset で起こす"
    "$PY" -m esptool --chip esp32c6 --port "$DUT_PORT" \
          --before default_reset --after watchdog_reset flash_id \
          >"$REPO/build/c6-wdtreset.log" 2>&1 \
        || die "watchdog_reset に失敗（build/c6-wdtreset.log）"
fi
#  seam には IDF プロジェクトが無い（ELF もアドレス解決に使わない）ので
#  esp_idf_monitor を直接呼ぶ。idf.py monitor が中で呼んでいるのと同じもの。
_mon_opt=""
[ "${WDT_RESET:-0}" = "1" ] && _mon_opt="--no-reset"
#  COLD=1: 真cold のリセット状態を台本側の open で上書きしないよう、
#  モニタもリセットをかけずに開く（電源断/投入は本台本の外で行われている前提）。
[ "$COLD" = "1" ] && _mon_opt="--no-reset"
#  段4 fix wave 1 (F2): 上の PY 選択と同じ理由で sort -V（詳細は先の注記）。
PY="${PY:-$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)}"
[ -n "$PY" ] || PY="$(ls -d "$HOME"/.espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort -V | tail -1)"
[ -n "$PY" ] || die "esptool/monitor 用 python が無い"
( script -qfc "$PY -m esp_idf_monitor $_mon_opt --port $DUT_PORT" /dev/null ) > "$OUT" 2>&1 &
SPID=$!
for ((i=0; i<CAPTURE_SEC; i++)); do
    sleep 1
    if /usr/bin/grep -qaE "$MARKERS" "$OUT" 2>/dev/null; then break; fi
    kill -0 "$SPID" 2>/dev/null || break
done
kill "$SPID" 2>/dev/null
#  段4 fix wave 1 (F1): pkill -f "esp_idf_monitor"/"idf_monitor" は
#  ホスト上の**全ての** monitor プロセス（他の DUT や他のセッションが
#  同時に開いているものを含む）を無差別に殺していた。本 DUT の
#  $DUT_PORT を起動コマンドラインに含めているもの（上の script -qfc の
#  コマンド文字列に --port $DUT_PORT が入っている）だけに絞る。
pkill -f "esp_idf_monitor.*${DUT_PORT}" 2>/dev/null
pkill -f "idf_monitor.*${DUT_PORT}"     2>/dev/null
sleep 1

#  ANSI と NUL を落として読める形にする（判定は呼び出し側が行う）
sed -i 's/\x1b\[[0-9;]*m//g' "$OUT" 2>/dev/null
say "採取 $( wc -l < "$OUT" ) 行 -> $OUT"

#  Round 2（段4 Task 6 レビュー）: 像の同定を採取物の隣に残す（AC-6b/7b が
#  次回から自己証明できるように）。<OUT の .log を除いた名前>.sha.txt。
#  焼いた run はこの run が書いた 3 本の sha256、NOFLASH/COLD の run は
#  「この run は書いていない」と、参考として SEAM_APP がディスク上に在ればその sha256。
SHA_OUT="${OUT%.log}.sha.txt"
{
    echo "# $(date '+%F %T')  COLD=$COLD NOFLASH=$NOFLASH  DUT=$DUT  cpu_freq/creds は像の中"
    if [ "$NOFLASH" != "1" ]; then
        echo "# written by this run (bootloader 0x0 / ptable 0x8000 / app 0x10000):"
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
