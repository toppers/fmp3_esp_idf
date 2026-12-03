#!/bin/bash
#
#  M5Stamp ESP32P4 へ方式(a) の fmp_loader を焼いて、USB-Serial/JTAG コンソールを採取する。
#  ==========================================================================
#  ESP32-P4 統合 段2（2026-08-14）。判定基準: 非公開作業記録/20260814-p4-stage2/AC.md
#
#  なぜ新設したか:
#    svn 側の `tools/fmp_loader/run_fmp_test.sh` は書込み先・モニタ先を
#    **`/dev/ttyACM0` に直書き**しており、環境変数での上書き手段が無い
#    （上流 `tools/README.md` 自身が「注意」として警告している）。
#    この PC は複数の板を同時に挿しているので、そのまま使うと**別の板を焼く**。
#    ⇒ 焼く前に MAC を照合し、違えば**書かずに落ちる**台本を新設した
#      （型は esp/boot/flash_and_capture_m5_cores3_usj.sh）。
#
#  P4 は内蔵 USB-Serial/JTAG が書込みとコンソールを兼ねるので、
#  **書込みも採取も同じポート**である（S3 seam の CH343 UART とはここが違う）。
#
#  使い方:
#    PROJ=<fmp_loader プロジェクトdir> bash esp/boot/flash_and_capture_p4_usj.sh
#  主な環境変数:
#    SEAM=1       seam の生イメージ（bootloader/ptable/app_xip.bin）を esptool で焼く
#                 （段4。PROJ は不要。SEAM_BOOTLOADER/SEAM_PTABLE/SEAM_APP で上書き可）
#    PROJ         IDF プロジェクトのディレクトリ（方式(a) では必須）
#    APP_BIN      $IDF_BUILD 内のアプリ .bin の名前（既定 fmp_loader.bin）。段T2 で追加——
#                 esp/p4probe/i2c_scan（読み取り専用の I2C 実測アプリ）は
#                 プロジェクト名が違うので i2c_scan.bin を渡す
#    IDF_BUILD    idf.py のビルドディレクトリ（既定 $PROJ/build）。段E で追加——
#                 Ethernet 構成は参照用ビルド（$PROJ/build。libeth.a のコンパイル命令の
#                 採取元）を潰さないよう別ディレクトリへ建てるので、焼く側も選べる必要がある
#    OUT          採取ログの出力先（既定 build/p4-capture.log）
#    CAPTURE_SEC  採取の最大秒数（既定 90）
#    MARKERS      これが出たら早期終了する ERE（既定は TTSP/例外の各マーカー）
#    DRYRUN=1     焼かずに点検だけ
#    NOFLASH=1    焼かずに採取だけ（既に焼いてある物を見る）
#    WDT_RESET=1  採取の前に **esptool の watchdog_reset** で起こし、モニタ側は
#                 --no-reset で開く（段v-2・2026-08-16 に追加）。
#                 **なぜ要るか（実測）**: Tab5 では通常の
#                 「RTS によるハードリセット」（esptool の hard_reset、および
#                 esp_idf_monitor が接続時に行うリセット）のあと、ROM が
#                   rst:0x17 (CHIP_USB_UART_RESET),boot:0x204 (DOWNLOAD(USB/UART0/SPI))
#                 と表示して**ダウンロードモードに入ったまま**になり、アプリが
#                 1 行も出さない。**焼いた物が悪いのか、起き方が悪いのかを
#                 取り違える**（本段で実際に取り違えかけた——既知良品の
#                 no-PSRAM 版でも同じ沈黙になることで切り分けられた）。
#                 `--after watchdog_reset` は RTC WDT でチップを起こすので
#                 ダウンロードモードに入らず、実測で正常起動した。
#                 既定は 0（従来どおり）。他の板の振る舞いは変えない。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"; cd "$REPO" || exit 1

#  採取ログの伏字化（fail-closed。他の採取台本 9 本と同じ作法）。
#  P4 は Wi-Fi を持たないので秘密が焼かれる経路は今のところ無いが、
#  「この台本だけ検査を外した」という例外を作らない。
. "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT

#  ---- 対象の板（ここを間違えたら他人の板を壊す。既定値は決め打ちにする）----
#
#  段E（2026-08-15）: P4 のボードが 2 枚になったので **DUT を名前で選べる**ようにした。
#    DUT=m5stamp （既定）… M5Stamp ESP32P4      xx:xx:xx:xx:98:86
#    DUT=poep4        … M5Stack Unit PoE-P4  xx:xx:xx:xx:b6:3e
#    DUT=tab5         … M5Stack Tab5         xx:xx:xx:xx:f4:45   （段T1/T2・2026-08-15 追加）
#  **既定は従来どおり m5stamp** なので、段2〜段4 の呼び出しは 1 文字も変えずに動く。
#
#  設計上の要点: **by-id のポート名を MAC から導く**。
#  従来は DUT_MAC と DUT_PORT が独立した既定値だったので、DUT_MAC だけを
#  上書きすると「MAC は PoE-P4・ポートは M5Stamp」という状態が作れてしまい、
#  MAC 照合は**別の板を見て通ってしまう**（照合対象と書込み対象がずれる）。
#  P4 の内蔵 USB-Serial/JTAG は by-id に MAC をそのまま含むので、導出できる。
#  DUT_PORT を明示指定すれば従来どおり上書きできる（そのときは自己責任）。
#
DUT="${DUT:-m5stamp}"
case "$DUT" in
    m5stamp) _dut_def_mac="$(dut_mac 9886)" ;;
    poep4)   _dut_def_mac="$(dut_mac b63e)" ;;
    tab5)    _dut_def_mac="$(dut_mac f445)" ;;
    *) echo "中止: DUT は m5stamp / poep4 / tab5（指定=$DUT）" >&2; exit 1 ;;
esac
DUT_MAC="${DUT_MAC:-$_dut_def_mac}"
DUT_PORT="${DUT_PORT:-/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(echo "$DUT_MAC" | tr 'a-z' 'A-Z')-if00}"
#  触れてはならない板（AC-0）。DUT がこの一覧に入っていたら何もしない。
#
#  段E（2026-08-15）は xx:xx:xx:xx:f4:45（M5Stack Tab5・ttyACM6）をここへ入れていた
#  ——「次段で使う板だから段E では触らない」ためである（段E README §9-5 の申し送り）。
#  **段T1/T2（2026-08-15）で Tab5 が DUT になったので一覧から外した**（DUT=tab5）。
#  外し忘れると焼けない＝安全側に倒れる作りなので、外す判断はここに記録して行う。
#  判定基準: 非公開作業記録/20260815-tab5-stageT12/AC.md §1
FORBIDDEN="$(dut_mac c260) $(dut_mac a744) $(dut_mac c894) $(dut_mac 86a8)
$(dut_mac 61b0) $(dut_mac f164) $(dut_mac 7384) $(dut_mac 5c64) $(dut_mac 4a58)"

PROJ="${PROJ:-}"
APP_BIN="${APP_BIN:-fmp_loader.bin}"
#  ---- SEAM=1: 方式(a)（IDF アプリ fmp_loader）ではなく seam の生イメージを焼く ----
#  段4（2026-08-14）で追加。PROJ（idf.py flash / idf.py monitor）ではなく
#  esptool write_flash で 3 本を直接置き、esp_idf_monitor で採取する。
#  既定のパスは「seam bootloader 台本の出力」と「preset seam-p4-smp の出力」。
SEAM="${SEAM:-0}"
SEAM_BOOTLOADER="${SEAM_BOOTLOADER:-$REPO/esp/boot/seam_p4/build/bootloader/bootloader.bin}"
SEAM_PTABLE="${SEAM_PTABLE:-$REPO/esp/boot/seam_p4/build/partition_table/partition-table.bin}"
SEAM_APP="${SEAM_APP:-$REPO/build/seam-p4-smp/xip/app_xip.bin}"
OUT="${OUT:-$REPO/build/p4-capture.log}"
CAPTURE_SEC="${CAPTURE_SEC:-90}"
MARKERS="${MARKERS:-TTSP_RESULT:|All check points passed|## Unexpected|## Assertion|## Internal|This test program is not necessary}"
DRYRUN="${DRYRUN:-0}"
NOFLASH="${NOFLASH:-0}"

say() { echo "[P4] $*"; }
die() { echo "" >&2; echo "中止: $*" >&2; exit 1; }

# ---------------------------------------------------------------- 0. 点検
if [ "$SEAM" = "1" ]; then
    for f in "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP"; do
        [ -f "$f" ] || die "seam のイメージが無い: $f"
    done
else
    [ -n "$PROJ" ] || die "PROJ（IDF プロジェクトdir）が空"
    IDF_BUILD="${IDF_BUILD:-$PROJ/build}"
    [ -d "$IDF_BUILD" ] || die "ビルド済みのディレクトリが無い: $IDF_BUILD"
    for f in "$APP_BIN" bootloader/bootloader.bin partition_table/partition-table.bin; do
        [ -f "$IDF_BUILD/$f" ] || die "イメージが無い: $IDF_BUILD/$f"
    done
fi
[ -e "$DUT_PORT" ] || die "DUT の by-id が無い: $DUT_PORT"

#  DUT が禁止一覧に入っていないこと（打ち間違いを構造で止める）
lc_mac="$(echo "$DUT_MAC" | tr 'A-Z' 'a-z')"
for m in $FORBIDDEN; do
    [ "$lc_mac" = "$m" ] && die "DUT_MAC が禁止一覧の板と一致する: $DUT_MAC"
done

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
[ -n "$PY" ] || PY="$(ls -d "$HOME"/.espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
[ -n "$PY" ] || die "esptool 用 python が無い"

# ------------------------------------------------- 1. 指紋（焼く前・read-only）
say "==== 1. 焼く前の同定（read-only）===="
say "  DUT=$DUT  期待 MAC=$DUT_MAC  port=$DUT_PORT"
FP="$("$PY" -m esptool --chip esp32p4 --port "$DUT_PORT" --no-stub --after no_reset flash_id 2>&1)" \
    || die "flash_id に失敗（DUT が応答しない）
$FP"
echo "$FP" | /usr/bin/grep -iE "Chip is|MAC:|Manufacturer|Device:|Detected flash size|Crystal" | sed 's/^/    /'

#  重要: MAC 照合は fail-closed。ここを通らない限り 1 バイトも書かない。
echo "$FP" | /usr/bin/grep -qi "MAC: *$DUT_MAC" \
    || die "MAC が一致しない。書込みを中止した
  期待 $DUT_MAC（別の板を掴んでいる可能性がある）"
echo "$FP" | /usr/bin/grep -qi "Chip is ESP32-P4" \
    || die "チップが ESP32-P4 ではない。書込みを中止した"
say "MAC OK: $DUT_MAC / ESP32-P4"

if [ "$DRYRUN" = "1" ]; then say "DRYRUN=1 のため、ここで終了（何も焼いていない）"; exit 0; fi

# ---------------------------------------------------------------- 2. 書込み
if [ "$NOFLASH" != "1" ]; then
    say "==== 2. 書込み（bootloader 0x2000 / ptable 0x8000 / app 0x10000）===="
    FL="$REPO/build/p4-flash.log"
    if [ "$SEAM" = "1" ]; then
        say "  seam: $(basename "$SEAM_BOOTLOADER") / $(basename "$SEAM_PTABLE") / $(basename "$SEAM_APP")"
        sha256sum "$SEAM_BOOTLOADER" "$SEAM_PTABLE" "$SEAM_APP" | sed 's/^/    /'
        "$PY" -m esptool --chip esp32p4 --port "$DUT_PORT" --baud 460800 \
              --before default_reset --after hard_reset write_flash \
              --flash_mode dio --flash_size 16MB --flash_freq 80m \
              0x2000 "$SEAM_BOOTLOADER" \
              0x8000 "$SEAM_PTABLE" \
              0x10000 "$SEAM_APP" >"$FL" 2>&1
    else
        say "  build dir: $IDF_BUILD"
        ( cd "$PROJ" && idf.py -B "$IDF_BUILD" -p "$DUT_PORT" flash ) >"$FL" 2>&1
    fi
    RC=$?
    [ "$RC" -eq 0 ] || { tail -30 "$FL" | sed 's/^/    /' >&2; die "flash が失敗（rc=$RC・$FL）"; }
    N="$(/usr/bin/grep -c "Hash of data verified" "$FL")"
    [ "$N" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $N）＝書込みが健全でない（$FL）"
    say "書込み OK（Hash of data verified x$N）"
fi

# ---------------------------------------------------------------- 3. 採取
say "==== 3. 採取（最大 ${CAPTURE_SEC}s・マーカーで早期終了）===="
mkdir -p "$(dirname "$OUT")"
: > "$OUT"
#  esp-idf-monitor は起動時にチップをリセットし、USB 再列挙にも追従する。
#  P4 は USB-JTAG がコンソールを兼ねるため、自前 pyserial で開くと
#  リセットで USB が切れて取りこぼす。上流 run_fmp_test.sh:37 と同じ方式にする。
if [ "${WDT_RESET:-0}" = "1" ]; then
    #  RTC WDT で起こしてから、モニタ側は**リセットせずに**開く（上のコメント参照）。
    #  ここで起こしてから接続するまでに数百 ms かかるので、**アプリ側は
    #  周期的に出力する**（1 回きりの出力は取り逃がす）ことを前提にする。
    say "  WDT_RESET=1: esptool --after watchdog_reset で起こす"
    "$PY" -m esptool --chip esp32p4 --port "$DUT_PORT" \
          --before default_reset --after watchdog_reset flash_id \
          >"$REPO/build/p4-wdtreset.log" 2>&1 \
        || die "watchdog_reset に失敗（build/p4-wdtreset.log）"
fi
if [ "$SEAM" = "1" ]; then
    #  seam には IDF プロジェクトが無い（ELF もアドレス解決に使わない）ので
    #  esp_idf_monitor を直接呼ぶ。idf.py monitor が中で呼んでいるのと同じもの。
    _mon_opt=""
    [ "${WDT_RESET:-0}" = "1" ] && _mon_opt="--no-reset"
    ( script -qfc "$PY -m esp_idf_monitor $_mon_opt --port $DUT_PORT" /dev/null ) > "$OUT" 2>&1 &
else
    ( cd "$PROJ" && script -qfc "idf.py -B $IDF_BUILD -p $DUT_PORT monitor" /dev/null ) > "$OUT" 2>&1 &
fi
SPID=$!
for ((i=0; i<CAPTURE_SEC; i++)); do
    sleep 1
    if /usr/bin/grep -qaE "$MARKERS" "$OUT" 2>/dev/null; then break; fi
    kill -0 "$SPID" 2>/dev/null || break
done
kill "$SPID" 2>/dev/null
pkill -f "esp_idf_monitor" 2>/dev/null
pkill -f "idf_monitor"     2>/dev/null
sleep 1

#  ANSI と NUL を落として読める形にする（判定は呼び出し側が行う）
sed -i 's/\x1b\[[0-9;]*m//g' "$OUT" 2>/dev/null
say "採取 $( wc -l < "$OUT" ) 行 -> $OUT"
exit 0
