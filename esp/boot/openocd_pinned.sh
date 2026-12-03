#!/bin/bash
#
#  openocd-esp32 を「板を固定してから」起動するラッパ（fail-closed）
#  ================================================================
#  ESP32-P4 統合 段5（2026-08-15）。判定基準: 非公開作業記録/20260815-p4-stage5/AC.md AC-J
#
#  なぜ要るか（事故の記録・段4 §7）:
#    段4 で `openocd -f board/esp32p4-builtin.cfg` を **アダプタのシリアルを
#    指定せずに** 起動したところ、openocd は VID/PID で最初に見つかった
#    USB-JTAG を掴み、**禁止一覧に載っている別の板**（XX:XX:XX:XX:4A:58、Xtensa 機）へ
#    接続した。実害は IDCODE スキャン（read-only）までで止まったが、
#    それは「Unsupported DTM version でターゲット同定に失敗した」という
#    **偶然**であって、設計上の安全ではない。
#    ⇒ **「気をつける」で終わらせない。**シリアル無指定は起動させない。
#
#  この台本が保証すること:
#    (1) `--serial <MAC>` が無ければ **openocd を 1 回も起動しない**。
#    (2) 指定された MAC が禁止一覧にあれば起動しない。
#    (3) その MAC の USB-JTAG が実在する（by-id に見える）ことを確かめてから起動する。
#    (4) openocd の出力に `esp_usb_jtag: serial (<MAC>)` が出たことを**事後にも**確かめる
#        （指定が効いていないビルドを黙って通さない）。
#    (5) 禁止一覧が `flash_and_capture_p4_usj.sh` の一覧と食い違ったら**止まる**
#        （写しが 2 つある状態を放置しない。片方だけ更新されたら検出する）。
#
#  この台本が保証しないこと:
#    - openocd の中で何をするか（`-c` の中身）は呼び手の責任である。
#    - JTAG 越しの書込み（flash write 等）を禁止はしない。板の固定だけを担う。
#
#  使い方:
#    bash esp/boot/openocd_pinned.sh --serial XX:XX:XX:XX:98:86 \
#         [--board-cfg board/esp32p4-builtin.cfg] [-c "init; halt; reg pc; shutdown"] ...
#    残りの引数はそのまま openocd へ渡す。
#  環境変数:
#    OCD_DIR   openocd-esp32 の導入先（既定は $HOME/.espressif/tools/openocd-esp32 の最新）
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u
REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"

say() { echo "[OCD] $*"; }
die() { echo "" >&2; echo "中止: $*" >&2; exit 1; }

SERIAL=""
BOARD_CFG="board/esp32p4-builtin.cfg"
ARGS=()
while [ "$#" -gt 0 ]; do
    case "$1" in
        --serial)    SERIAL="${2:-}"; shift 2 || die "--serial の値が無い" ;;
        --board-cfg) BOARD_CFG="${2:-}"; shift 2 || die "--board-cfg の値が無い" ;;
        *)           ARGS+=("$1"); shift ;;
    esac
done

#  (1) シリアル無指定は起動させない
[ -n "$SERIAL" ] || die "--serial <MAC> は必須である（無指定の openocd は
  VID/PID で最初に見つかった板を掴む＝別の板に接続する。段4 §7 の事故）。
  例: bash esp/boot/openocd_pinned.sh --serial XX:XX:XX:XX:98:86 -c \"init; halt; reg pc; shutdown\""

SERIAL_UC="$(echo "$SERIAL" | tr 'a-z' 'A-Z')"
SERIAL_LC="$(echo "$SERIAL" | tr 'A-Z' 'a-z')"
echo "$SERIAL_UC" | /usr/bin/grep -qE '^([0-9A-F]{2}:){5}[0-9A-F]{2}$' \
    || die "--serial は MAC 形式で指定すること（指定=$SERIAL）"

#  ---- 禁止一覧（触れてはならない板）----
#  ここは flash_and_capture_p4_usj.sh の FORBIDDEN の**写し**である。
#  写しが 2 つある状態は腐るので、下で機械照合して食い違ったら止める。
FORBIDDEN="$(dut_mac c260) $(dut_mac a744) $(dut_mac c894) $(dut_mac 86a8)
$(dut_mac 61b0) $(dut_mac f164) $(dut_mac 7384) $(dut_mac 5c64) $(dut_mac 4a58)"

#  (5) 写しの整合を機械で確かめる（fail-closed）。
#      相手の台本を書き換えないのは、並行セッションが実行中の台本を
#      作業中に変えないため（同一 repo・同一実機の並行運用がある）。
SRC="$REPO/esp/boot/flash_and_capture_p4_usj.sh"
[ -f "$SRC" ] || die "禁止一覧の照合元が無い: $SRC"
OTHER="$(sed -n '/^FORBIDDEN="/,/"$/p' "$SRC" | sed 's/^FORBIDDEN="//; s/"$//')"
[ -n "$(echo "$OTHER" | tr -d '[:space:]')" ] || die "照合元から禁止一覧を読めなかった（$SRC の書式が変わった？）"
a="$(echo "$FORBIDDEN" | tr ' \n' '\n\n' | tr 'A-Z' 'a-z' | sed '/^$/d' | sort)"
b="$(echo "$OTHER"     | tr ' \n' '\n\n' | tr 'A-Z' 'a-z' | sed '/^$/d' | sort)"
if [ "$a" != "$b" ]; then
    echo "--- 本台本 ---"; echo "$a"; echo "--- $SRC ---"; echo "$b"
    die "禁止一覧が 2 箇所で食い違っている。どちらが正しいかを人が決めるまで動かさない"
fi
NFORB="$(echo "$a" | wc -l)"
[ "$NFORB" -ge 1 ] || die "禁止一覧が空（検査が空振りしている）"

#  (2) 指定 MAC が禁止一覧にあれば起動しない
for m in $a; do
    [ "$SERIAL_LC" = "$m" ] && die "--serial が禁止一覧の板と一致する: $SERIAL"
done

#  (3) その板が実在するか（by-id に MAC がそのまま出る）
BYID="/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_${SERIAL_UC}-if00"
[ -e "$BYID" ] || die "指定 MAC の USB-JTAG が見つからない: $BYID
  （板が挿さっていないか、MAC の綴りが違う）"

#  openocd の導入先
OCD_DIR="${OCD_DIR:-$(ls -d "$HOME"/.espressif/tools/openocd-esp32/*/openocd-esp32 2>/dev/null | sort | tail -1)}"
[ -n "$OCD_DIR" ] && [ -x "$OCD_DIR/bin/openocd" ] || die "openocd-esp32 が見つからない（OCD_DIR=$OCD_DIR）"

LOG="${OCD_LOG:-$REPO/build/openocd-pinned.log}"
mkdir -p "$(dirname "$LOG")"

say "板を固定して起動する: serial=$SERIAL_UC  board-cfg=$BOARD_CFG"
say "  openocd: $OCD_DIR"
say "  by-id  : $BYID"
say "  log    : $LOG"

#  `adapter serial` は **cfg より先に**評価される必要があるので -c を前に置く
"$OCD_DIR/bin/openocd" -s "$OCD_DIR/share/openocd/scripts" \
    -c "adapter serial $SERIAL_UC" \
    -f "$BOARD_CFG" \
    "${ARGS[@]}" 2>&1 | tee "$LOG"
RC="${PIPESTATUS[0]}"

#  (4) 指定が実際に効いたことを事後にも確かめる（パイプの $? を取り違えない）
if ! /usr/bin/grep -qi "serial ($SERIAL_UC)" "$LOG"; then
    echo "" >&2
    echo "警告: openocd の出力に 'esp_usb_jtag: serial ($SERIAL_UC)' が無い。" >&2
    echo "  掴んだ板が指定と同じである確証が無いので、非 0 で終わる。" >&2
    /usr/bin/grep -i "serial (" "$LOG" | sed 's/^/    /' >&2
    exit 2
fi
say "対象の確認 OK（esp_usb_jtag: serial ($SERIAL_UC)）  openocd rc=$RC"
exit "$RC"
