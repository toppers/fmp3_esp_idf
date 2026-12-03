#!/bin/bash
#
#  S6-c（段階2）実機補測：M5Stack CoreS3 へ **1 回だけ**書込み、電源断を挟んで
#  **N 回**起動し、Grove Port C の外部 USB-UART から各 run を個別に採取する。
#
#  人の操作は不要（S6-b と違いタッチ操作を伴わない）。
#  AC は焼く前に 非公開作業記録/20260721-m5-stage2/S6c-plan.md §3 へ書いてある。
#    本スクリプトは機械判定できる部分だけを §6 で出す（解釈は plan 側が正）。
#
#  使い方:
#      DRYRUN=1 bash esp/boot/flash_and_capture_m5_cores3_s6c.sh   # 触らず点検だけ
#      bash esp/boot/flash_and_capture_m5_cores3_s6c.sh
#
#  環境変数:
#      DRYRUN=1      … 電源操作・書込み・採取を一切せず、前提条件の点検だけ行う
#      NRUN          … 起動回数（既定 5。AC-3 の頻度計測に使う）
#      CAPTURE_SEC   … 1 run あたりの採取秒数（既定 45）
#      OUTDIR        … 採取先ディレクトリ（既定 build/s6c）
#
#  ------------------------------------------------------------------------
#  このPCでの機材（2026-07-22 実測。前任の記録とは違う。現物が正）
#  ------------------------------------------------------------------------
#   前任記録: Acroname USBHub3c(0xF825534A) port4 / USB パス 1-2.3.4 /
#             制御は python3 ~/bin/usbhub3c_ctl.py
#   現物  : VirtualHere 4-Port Hub `1-5` の port 4（1-5.4）。
#             `~/bin/usbhub3c_ctl.py` は**存在しない**。`uhubctl` を使う。
#   確認法 : udevadm info -q path -n /dev/ttyACM0   → .../usb1/1-5/1-5.4/...
#            sudo uhubctl                          → 各 port の機器（MAC 入り）
#
#   hub 1-5  .2 = CP2102 "0001"    観測用 UART（記録は「PC 直結・ハブの影響外」
#                                    と言うが実際は同一ハブ上。port 単位なら無害）
#            .3 = CP2104 0213F749  M5Core Basic
#            .4 = CoreS3 DUT xx:xx:xx:xx:73:84   2026-07-22 時点
#
#   2026-07-24 実測：**DUT は port 4 → port 1 へ移っていた**（同じ PC・同じハブ）。
#      udevadm info -q path -n /dev/ttyACM0 → .../usb1/1-5/1-5.1/...
#      sudo uhubctl -l 1-5 → Port 1 に XX:XX:XX:XX:73:84 / Port 2 に CP2102 "0001"
#      Port 3・4 は「0100 power」（機器なし。M5Core Basic は外れている）
#      ⇒ HUB_PORT を 1 にする。直さなくても fail-closed で中止するだけで
#        事故にはならない（実際 port 4 のままだと「投入後も現れない」で止まる）が、
#        **記録ではなく現物を正とする**という作法どおり引き直した。
#   hub 1-6  .3/.4 = 別プロジェクト側（触らない）
#
#   `uhubctl -p 4` を `-l 1-5` **無し**で打つと**両ハブの port 4**（＝1-6.4 の
#      別プロジェクト機）も落ちる。本スクリプトは必ず -l を付け、さらに実行前に
#      「1-5 の port4 に居るのが DUT の MAC であること」を uhubctl 出力で照合する。
#
#  ------------------------------------------------------------------------
#  fail-closed の設計（段階1 の事故を繰り返さないため。s6a/s6b と同じ作法）
#  ------------------------------------------------------------------------
#   1. MAC 照合が一致しない限り書込みへ進まない
#   2. by-id パス（MAC を含む）だけを使う。ttyACM/ttyUSB 番号は使わない
#   3. 焼く前に「計装が ELF に実在するか」を nm と grep -aF で検査する
#      （strings は非 ASCII を区切るので日本語マーカを誤判定する）
#   4. Hash of data verified を 3 イメージぶん確認
#   5. 書込み前後に物理電源断
#   6. パイプの rc は PIPESTATUS[0] で見る（A-6。sed の rc を見ない）
#
#   AXP2101 への独自レジスタ書込みは一切しない（走査は scanID＝アドレス
#     フェーズのみ、読み出しは readRegister8）。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u

REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"

# ---- 対象 DUT（リテラル。変数化して取り違えないこと）------------------------
DUT_MAC="$(dut_mac 7384)"
DUT_PORT="/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(dut_mac_uc 7384)-if00"
HUB_LOC="1-5"          # 必ず指定する（無いと 1-6.4 の別プロジェクト機も落ちる）
HUB_PORT=1             # 2026-07-24 現物で引き直し（旧 4）。上のコメント参照

# ---- 観測用の外部 USB-UART（Grove Port C: G18=R / G17=T）--------------------
UART_PORT="/dev/serial/by-id/usb-Silicon_Labs_CP2102_USB_to_UART_Bridge_Controller_0001-if00-port0"
UART_BAUD=115200

# ---- 書込むイメージ（UART 採取なので A1_CONSOLE_USJ=OFF ビルド）------------
BL="$REPO/esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin"
PT="$REPO/esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin"
#  APP/ELF は環境変数で上書きできる（NRUN/CAPTURE_SEC/OUTDIR と同じ作法）。
#    既定は従来どおり build/seam-s3-m5-uart。
#  なぜ要るか（2026-07-25）: `-DA1_M5_FAST_BOOT=ON` のような**別ディレクトリの
#    派生ビルド**を焼くとき、既定ディレクトリを上書きしてしまうと、後日そこを
#    「既定ビルド」と思って使い **[S6A] 60s 完走 を誤主張する**罠になる。
#    ビルドディレクトリを取り違えないよう、焼く対象だけを差し替えられるようにする。
#    使用例: APP=$PWD/build/m5-fast/xip/app_xip.bin ELF=$PWD/build/m5-fast/xip/fmp_xip.elf \
#            NRUN=1 bash esp/boot/flash_and_capture_m5_cores3_s6c.sh
APP="${APP:-$REPO/build/seam-s3-m5-uart/xip/app_xip.bin}"
ELF="${ELF:-$REPO/build/seam-s3-m5-uart/xip/fmp_xip.elf}"

NRUN="${NRUN:-5}"
#  CAPTURE_SEC の下限に注意（2026-07-22 実測で 45s では足りなかった）。
#    m5_gfx_run() の **60 秒 liveness ループ**（m5_cores3_eval_gfx.cpp:994-1014、
#    段階1 AC(iii)）が先に走るので、M5Unified 経路の [M5U] / [AC] / [AC-I2C] /
#    [HEAP-*] はそれより後にしか出ない。45s だと液晶描画と PT Touch までしか
#    採れず、AC-1/2/5/6 が「沈黙」になる（到達しなかったのではなく窓が短いだけ、
#    という両義性を作ってしまう）。S5/S6a が 90s だったのはこのため。
CAPTURE_SEC="${CAPTURE_SEC:-120}"
OUTDIR="${OUTDIR:-$REPO/build/s6c}"
#  採取ログの伏字化（秘密がログに焼かれるのを止める。scripts/redact_secrets.sh）
#  repo root は台本冒頭で 1 度だけ解決する。解決できなければ**採取を始めない**。
#    トラップから `|| true` と `>/dev/null 2>&1` を外した（fail-open だった。
#    詳細と失敗経路 2 つは esp/boot/redact_on_exit.sh の冒頭に書いてある）。
. "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT
DRYRUN="${DRYRUN:-0}"

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
TC="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_*/xtensa-esp-elf/bin 2>/dev/null | sort | tail -1)"

die() { echo "" >&2; echo "中止: $*" >&2; exit 1; }
say() { echo "[S6c] $*"; }

hub_off() { sudo uhubctl -l "$HUB_LOC" -p "$HUB_PORT" -a off >/dev/null 2>&1; }
hub_on()  { sudo uhubctl -l "$HUB_LOC" -p "$HUB_PORT" -a on  >/dev/null 2>&1; }

# =========================================================================
#  段階 0：焼く前の点検（DRYRUN でもここまでは必ず走る）
# =========================================================================
say "==== 0. 前提条件の点検（ボードにはまだ触れない）===="

[ -n "$PY" ] || die "esptool 用 python が見つからない"
[ -n "$TC" ] || die "xtensa ツールチェーンが見つからない"
command -v uhubctl >/dev/null 2>&1 || [ -x /usr/sbin/uhubctl ] \
    || die "uhubctl が無い（物理電源断ができない）"

for f in "$BL" "$PT" "$APP" "$ELF"; do
    [ -f "$f" ] || die "イメージが無い: $f
  → 先に次を実行すること:
     cmake --preset seam-s3-m5 -B build/seam-s3-m5-uart -DA1_CONSOLE_USJ=OFF
     cmake --build build/seam-s3-m5-uart"
done
say "app_xip.bin sha256 = $(sha256sum "$APP" | cut -d' ' -f1)"

# ---- ハブのポート同定（記録ではなく現物で確かめる）------------------------
#
#  2026-07-22 実測の運用欠陥と、その直し方:
#    本スクリプトは段階 5 で port を電源断して終わる。すると**次回起動時に
#    DUT が列挙されず MAC を確認できない**ため、以前の実装は自分の後始末の
#    せいで必ず中止していた（＝連続実行できない）。
#  安全性を落とさずに直す:
#      (a) port に DUT の MAC が見えている            → そのまま OK
#      (b) port が off／機器なし                      → **投入してから**再照合。
#          投入は「電源を入れる」だけで、他ポートにも走行中の実験にも影響しない。
#          再照合で MAC が違えば**即座に電源断して中止**する。
#      (c) port に別の機器が見えている                → 即中止（投入もしない）
#    これで「知らない機器を落とす」経路は残らない。
say "---- ハブ $HUB_LOC port $HUB_PORT の現物確認 ----"
hub_status() { sudo uhubctl -l "$HUB_LOC" 2>&1; }
HUBOUT="$(hub_status)" || die "uhubctl -l $HUB_LOC が失敗した"
echo "$HUBOUT" | sed 's/^/    /'
PORTLINE="$(echo "$HUBOUT" | /usr/bin/grep -E "^[[:space:]]*Port $HUB_PORT:")"

if echo "$PORTLINE" | /usr/bin/grep -qi "$DUT_MAC"; then
    say "ハブ同定 OK: $HUB_LOC port $HUB_PORT = $DUT_MAC（給電済み）"
elif echo "$PORTLINE" | /usr/bin/grep -qE "off|power$" && \
     ! echo "$PORTLINE" | /usr/bin/grep -q "\["; then
    #  (b) 機器の記述 [..] が無い＝繋がっていないか給電されていない。
    say "port $HUB_PORT は非給電/未列挙（前回の後始末）。投入して再照合する。"
    #  2026-07-22 修正: ここで hub_on だけを打つと、`0100 power`（給電中だが
    #    未列挙）のときに **no-op になって何も起きない**。実際に 2 回連続で
    #    「投入後も現れない」と誤診して中止していた（投入していないのだから
    #    現れるはずがない）。off を必ず先に打って完全な電源断を挟む。
    hub_off; sleep 2
    hub_on || die "電源投入に失敗"
    for _i in $(seq 1 40); do [ -e "$DUT_PORT" ] && break; sleep 0.5; done
    HUBOUT="$(hub_status)"
    PORTLINE="$(echo "$HUBOUT" | /usr/bin/grep -E "^[[:space:]]*Port $HUB_PORT:")"
    echo "$PORTLINE" | sed 's/^/    /'
    if ! echo "$PORTLINE" | /usr/bin/grep -qi "$DUT_MAC"; then
        hub_off
        die "投入後も port $HUB_PORT に DUT($DUT_MAC) が現れない。**電源を戻して中止した**。
     現物で port を引き直すこと:
       udevadm info -q path -n \$(readlink -f $DUT_PORT)"
    fi
    say "ハブ同定 OK: $HUB_LOC port $HUB_PORT = $DUT_MAC（投入後に確認）"
else
    #  (c) 別の機器が見えている。投入も電源断もしない。
    die "ハブ $HUB_LOC の port $HUB_PORT に DUT($DUT_MAC) 以外の機器が見える。
  → **電源操作を一切していない**。別のボードを落とすところだった。
     実測: $PORTLINE"
fi

# ---- 計装が本当にリンクされているか（焼く前に保証する）--------------------
say "---- 計装の実在検査 ----"
for sym in m5_unified_collect_ac m5_heap_report m5_sbrk_report m5_putc_now_ext \
           m5_uart_stall_count m5_begin_trace_nenters m5_stub_trace_nsites \
           m5_route_u0txd_portc; do
    "$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -qE " [Tt] ${sym}\$" \
        || die "計装関数が ELF にリンクされていない: $sym"
done
while IFS= read -r s; do
    [ -n "$s" ] || continue
    /usr/bin/grep -aqF "$s" "$ELF" || die "採取マーカ文字列が ELF に無い: $s"
done <<'MARKERS'
==== [AC] S5 collect BEGIN ====
==== [AC] S5 collect END (all items captured) ====
[AC] VERDICT board=PASS_CORES3
[AC-I2C] 0x69 BMI270b ack=
[AC-I2C] 0x11 BMM150b ack=
[HEAP-SBRK]   caller PC=
[HEAP-SBRK] 縮小要求(incr<0)拒否=
[BEGIN] ->
PT Touch_FT5x06::init
MARKERS
say "  S6-c 新規計装（0x69 走査／_sbrk 呼出し元／縮小カウンタ）も ELF に実在"

#  ------------------------------------------------------------------------
#  begin-trace の `__wrap_` 検査（2026-07-26 に**強くした**）
#  ------------------------------------------------------------------------
#  旧: `grep -c " T __wrap__Z"` が **13 に等しいこと**だけを見ていた。
#  これには 2 つの穴がある:
#    (1) **名前を 1 本取り違えても本数は 13 のまま通る**（何を包んだかを見ていない）
#    (2) **別の目的で C++ 関数を包むと、正しい変更なのに中止する**
#        （実際 2026-07-26 に lgfx spi の 3 本を足して 16 になり、ここで止まった）
#  ⇒ **13 本を名前で 1 本ずつ検査する**。これは旧検査より**強い**
#    （本数一致では見つからない取り違えを見つける）。
#  本数の下限も見る（13 未満なら上の全件検査で必ず落ちるので冗長だが、
#    「0 本なのに通った」を二重に防ぐ）。
_nw="$("$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -c " T __wrap__Z")"
_miss=0
while read -r _s; do
    [ -n "$_s" ] || continue
    "$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -qF " T __wrap_$_s" \
        || { echo "  begin-trace の __wrap_ が無い: $_s"; _miss=$((_miss + 1)); }
done <<'WRAPS'
_ZN5m5gfx5M5GFX9init_implEbb
_ZN2m59M5Unified16_check_boardtypeEN4lgfx6boards7board_tE
_ZN2m59M5Unified13_setup_pinmapEN4lgfx6boards7board_tE
_ZN2m59M5Unified10_setup_i2cEN4lgfx6boards7board_tE
_ZN2m59M5Unified10_setup_ledEN4lgfx6boards7board_tE
_ZN2m59M5Unified6_beginERKNS0_8config_tE
_ZN2m511Power_Class5beginEv
_ZN2m59M5Unified12_begin_audioERNS0_8config_tE
_ZN2m59M5Unified6updateEv
_ZN2m59M5Unified14_begin_rtc_imuERKNS0_8config_tE
_ZN2m59RTC_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE
_ZN2m59IMU_Class5beginEPNS_9I2C_ClassEN4lgfx6boards7board_tE
_ZN4lgfx2v112Touch_FT5x064initEv
WRAPS
[ "$_miss" = "0" ] || die "begin-trace の __wrap_ が $_miss 本欠けている（名前で検査した）"
[ "$_nw" -ge 13 ] || die "__wrap__Z の総数が 13 未満（実測 $_nw）"
say "  begin-trace の __wrap_ 13 本を**名前で**確認（C++ wrap の総数は $_nw）"
_usj="$("$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -c "usbjtag")"
[ "$_usj" = "0" ] || die "USJ 経路がリンクされている（A1_CONSOLE_USJ=OFF でビルドし直すこと）"
_un="$("$TC/xtensa-esp32s3-elf-nm" -u "$ELF" | wc -l)"
[ "$_un" = "0" ] || die "未定義参照が $_un 本ある"

#  NC ビルドを実機へ焼かない（S6-b の合成タッチ注入）。
if /usr/bin/grep -aqF "[S6B] NC-FAKE-BUILD" "$ELF"; then
    die "NC-FAKE ビルドを実機へ焼こうとしている（-DM5U_S6B_NC_FAKE=OFF で焼き直すこと）"
fi
#
#  2026-07-25 追加: **判定用の negative control ビルド**（AC-V3/V4 の
#  `A1_M5_NC_STREAM` / `A1_M5_NC_STRIDE`）も検出する。
#
#  【なぜ要るか】上の NC-FAKE ガードは `[S6B] NC-FAKE-BUILD` **だけ**を見ており、
#  新しい NC マーカを見ていなかった。そのため NC ビルドは**素通りで焼けてしまい**、
#  実際に **DUT へ負対照イメージが載ったまま残った**（2026-07-25・実機 p28c の後）。
#  そのとき board を守ったのは「復旧を最後に焼く」という**人間側の指示順序だけ**だった。
#  ⇒ **焼けなくするのではなく（PC には焼く必要がある）、明示的な opt-in を要求する。**
#    NC を焼いたことが後から分かるよう、警告を大きく出す。
if /usr/bin/grep -aqF "NC 有効" "$ELF" || /usr/bin/grep -aqF "NC: stride" "$ELF"; then
    if [ "${ALLOW_NC:-0}" != "1" ]; then
        die "判定用 negative control ビルドを焼こうとしている（AC-V3/V4 用）。
  意図的なら ALLOW_NC=1 を付けて実行すること。
  このイメージは既定判定を意図的に壊すので、**焼いたあと必ず既定ビルドへ戻すこと**。"
    fi
    say "警告: negative control ビルドを焼く（ALLOW_NC=1）。"
    say "このイメージは判定を意図的に壊す。**採取後は既定ビルドへ焼き戻すこと。**"
fi
#
#  2026-07-25 追加: **位相摂動ビルド**（`A1_M5_CAM_PHASE_US`）も同じ扱いにする。
#
#  【なぜ】上の NC ガードを足したときに**位相ビルドを入れ忘れた**。その結果
#  位相スイープの後、DUT に `A1_M5_CAM_PHASE_US=40000` のイメージが載ったまま残った。
#  NC ガードを足した「同じ穴」を、同じ日にもう一度踏んだ。
#  ⇒ **既定でない試験用イメージは、種類を問わず opt-in を要求する。**
if /usr/bin/grep -aqF "位相をずらす意味のない遅延" "$ELF"; then
    if [ "${ALLOW_NC:-0}" != "1" ]; then
        die "位相摂動ビルド（A1_M5_CAM_PHASE_US）を焼こうとしている。
  意図的なら ALLOW_NC=1 を付けて実行すること。
  これは positive control 専用で、判定のタイミング条件を意図的にずらす。
  **採取後は必ず既定ビルドへ戻すこと。**"
    fi
    say "警告: 位相摂動ビルドを焼く（ALLOW_NC=1）。**採取後は既定ビルドへ戻すこと。**"
fi
#  [PC-INT] は S6-c#3 でゲートした。既定ビルドに残っていたらゲートが効いていない。
if /usr/bin/grep -aqF "[PC-INT] >>>>" "$ELF"; then
    die "[PC-INT] の文字列が ELF に在る＝M5_DIAG_STAGE1 ゲートが効いていない
  （S6-c#3。-DM5_DIAG_STAGE1=OFF＝既定 でビルドし直すこと）"
fi
say "計装の実在検査: OK（関数 8 / マーカ 9 / __wrap_ 13 を名前で / USJ 0 / 未定義 0 / NC 無し / PC-INT 無し）"

[ -e "$UART_PORT" ] || die "観測用 CP2102(serial 0001) が見つからない: $UART_PORT
  → Grove Port C に外部 USB-UART が接続されているか確認すること。"
say "観測系: $UART_PORT ($UART_BAUD bps) OK"

mkdir -p "$OUTDIR"

if [ "$DRYRUN" = "1" ]; then
    say "DRYRUN=1 のためここで終了（ボードには一切触れていない）"
    exit 0
fi

# =========================================================================
#  段階 1：物理電源断 → 投入
# =========================================================================
say "==== 1. ハブ $HUB_LOC port $HUB_PORT を物理電源断 → 再投入 ===="
hub_off || die "電源断に失敗"
sleep 3
hub_on  || die "電源投入に失敗"
for _i in $(seq 1 40); do [ -e "$DUT_PORT" ] && break; sleep 0.5; done
[ -e "$DUT_PORT" ] || die "DUT の by-id パスが現れない: $DUT_PORT
  （ttyACM 番号での代替は禁止）"
say "DUT 列挙: $DUT_PORT"

# =========================================================================
#  段階 2：MAC 照合（fail-closed）
# =========================================================================
say "==== 2. MAC 照合（期待 $DUT_MAC）===="
MACOUT="$("$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" read_mac 2>&1)"
echo "$MACOUT" | sed 's/^/    /'
echo "$MACOUT" | /usr/bin/grep -qi "MAC: *$DUT_MAC" \
    || die "MAC が一致しない。**書込みを中止した**。期待: $DUT_MAC"
say "MAC 一致: $DUT_MAC"

# =========================================================================
#  段階 3：書込み（1 回だけ。以降の run は同一イメージで起動し直す）
# =========================================================================
say "==== 3. 書込み（BL@0x0 / PT@0x8000 / app@0x10000・リセットしない）===="
FLASHLOG="$(mktemp)"
"$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --baud 921600 --after no_reset \
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x0     "$BL" \
    0x8000  "$PT" \
    0x10000 "$APP" 2>&1 | tee "$FLASHLOG"
RC=${PIPESTATUS[0]}
[ "$RC" -eq 0 ] || die "esptool write_flash が失敗 (rc=$RC)"
NHASH="$(/usr/bin/grep -c "Hash of data verified" "$FLASHLOG")"
[ "$NHASH" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $NHASH）"
say "書込み OK（Hash of data verified × $NHASH）／チップはまだ起動していない"

# =========================================================================
#  段階 4：N 回の起動＋採取（同一イメージ。AC-3 の頻度計測）
# =========================================================================
for i in $(seq 1 "$NRUN"); do
    OUT="$OUTDIR/s6c-run$i.log"
    say "==== 4-$i. run $i/$NRUN の採取（${CAPTURE_SEC}s）→ $(basename "$OUT") ===="

    if [ "$i" -gt 1 ]; then
        #  2 回目以降は真の電源断を挟む（同一イメージの cold boot を N 回得る）。
        hub_off; sleep 3; hub_on
        for _i in $(seq 1 40); do [ -e "$DUT_PORT" ] && break; sleep 0.5; done
        [ -e "$DUT_PORT" ] || die "run $i: DUT が再列挙されない"
    fi

    READY="$(mktemp -u)"
    python3 - "$UART_PORT" "$UART_BAUD" "$CAPTURE_SEC" "$OUT" "$READY" <<'PYEOF' &
import serial, sys, time
port, baud, sec, out, ready = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4], sys.argv[5]
buf = b''
ser = None
#  open できるまでは時計を始めない。open 前に「採取中」と言ってはならない
#    （S5 の頭切れ＝書込み後に open したことが最大の欠陥だった）。
t0 = time.time()
while ser is None and (time.time() - t0) < 20.0:
    try:
        ser = serial.Serial(port, baud, timeout=0.2)
    except OSError:
        time.sleep(0.05)
if ser is None:
    sys.stderr.write("[S6c] シリアルを open できなかった\n")
    sys.exit(1)
ser.reset_input_buffer()
open(ready, 'w').write('ok')       # ← ホストが線を見ている、の合図
end = time.time() + sec
while time.time() < end:
    try:
        d = ser.read(4096)
        if d:
            buf += d
    except OSError:
        try: ser.close()
        except Exception: pass
        ser = None
        while ser is None and time.time() < end:
            try: ser = serial.Serial(port, baud, timeout=0.2)
            except OSError: time.sleep(0.05)
if ser is not None:
    try: ser.close()
    except Exception: pass
open(out, 'wb').write(buf)
print("[S6c] 採取 %d バイト -> %s" % (len(buf), out))
PYEOF
    CAPPID=$!

    for _i in $(seq 1 60); do [ -e "$READY" ] && break; sleep 0.5; done
    [ -e "$READY" ] || { kill "$CAPPID" 2>/dev/null; die "run $i: 採取プロセスが serial を open できなかった
  → この状態でリセットすると S5 と同じ頭切れが起きる。**リセットしていない**。"; }
    rm -f "$READY"
    say "  採取プロセスが線を見ている。ここでリセットする。"

    "$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --after watchdog_reset flash_id 2>&1 \
        | sed 's/^/    /'
    RSTRC=${PIPESTATUS[0]}
    [ "$RSTRC" -eq 0 ] || die "run $i: リセット用の esptool 呼出しが失敗した (rc=$RSTRC)"

    wait "$CAPPID"
done

# =========================================================================
#  段階 5：後始末（物理電源断）
# =========================================================================
say "==== 5. ハブ $HUB_LOC port $HUB_PORT を物理電源断 ===="
hub_off || echo "[S6c] 電源断に失敗。手動で切ること" >&2

# =========================================================================
#  段階 6：一次判定（機械判定できる部分だけ。解釈は S6c-plan.md §3 が正）
# =========================================================================
say "==== 6. 一次判定（AC 表は 非公開作業記録/20260721-m5-stage2/S6c-plan.md §3）===="
for i in $(seq 1 "$NRUN"); do
    OUT="$OUTDIR/s6c-run$i.log"
    [ -f "$OUT" ] || { echo "  run $i: ログが無い"; continue; }
    #  「空欄」を「値が 0」と読み違えないため、取れなかった項目は - ではなく
    #    MISSING と出す（沈黙の一義化）。AC-1/2/5 が MISSING なら採取窓が短い疑い。
    f() { local v; v="$(/usr/bin/grep -aoE "$2" "$1" | head -1)"; echo "${v:-MISSING}"; }
    printf "  run %d: %6d B\n" "$i" "$(stat -c%s "$OUT")"
    printf "      board   : %s\n" "$(f "$OUT" '\[AC\] VERDICT board=[A-Z_0-9]+')"
    printf "      BMI270  : %s / %s\n" \
        "$(f "$OUT" '0x68 BMI270a ack=0x[0-9a-f]+')" "$(f "$OUT" '0x69 BMI270b ack=0x[0-9a-f]+')"
    printf "      BMM150  : %s / %s / %s / %s\n" \
        "$(f "$OUT" '0x10 BMM150a ack=0x[0-9a-f]+')" "$(f "$OUT" '0x11 BMM150b ack=0x[0-9a-f]+')" \
        "$(f "$OUT" '0x12 BMM150c ack=0x[0-9a-f]+')" "$(f "$OUT" '0x13 BMM150d ack=0x[0-9a-f]+')"
    printf "      PT init : %s\n" \
        "$(/usr/bin/grep -aoE '<- PT Touch_FT5x06::init = [0-9]+' "$OUT" | tr -d '\r' | tr '\n' ' ')"
    printf "      PC-INT  : %s 行（期待 0）\n" "$(/usr/bin/grep -acF '[PC-INT]' "$OUT")"
    printf "      sbrk    : ncall=%s nrec=%s\n" \
        "$(f "$OUT" '_sbrk 呼出し回数=[ ]*0x[0-9a-f]+')" "$(f "$OUT" '呼出し元 記録件数=[ ]*0x[0-9a-f]+')"
done
say "AC-3（PT 1 回目失敗の頻度）は plan §3 の表に沿って人が数えること。"
say "  各 run の PT 返り値: grep -aF 'PT Touch_FT5x06::init' <log>"
