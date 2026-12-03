#!/bin/bash
#
#  ==========================================================================
#  [DEPRECATED]（2026-07-21・ブランチレビュー A-6）このスクリプトを新規に使わない
#  ==========================================================================
#  【欠陥】採取窓の**頭切れ**がある。本スクリプトは「書込み → その後に serial を
#  open」という順序なので、open が間に合わず**起動直後のログを取りこぼす**。
#  S6-a はこれを「S5 の最大の欠陥」と断じ、`open → READY 合図 → リセット` の
#  順序で根治した。本スクリプトを再実行すると 1 run を無駄にする。
#
#  【代わりに使うもの】
#      esp/boot/flash_and_capture_m5_cores3_s6a.sh   （描画の非退行）
#      esp/boot/flash_and_capture_m5_cores3_s6b.sh   （タッチ実操作）
#  いずれも「採取プロセスが線を見ていること」を READY ファイルで確認してから
#  リセットを発行する。新しい採取を書くときもこの順序を踏襲すること。
#
#  【なぜ消さずに残すか】S5 の実機 run #1（`非公開作業記録/20260721-m5-stage2/
#  S5-realhw-run1.log.gz` と S5-analysis.md）を**再現した当時のスクリプト**であり、
#  記録の出所として意味がある。機能は無改変で残置する（Direct Boot XIP 系の
#  `[DEPRECATED]` 慣行と同型）。
#  ==========================================================================
#
#  S5（段階2）実機 run #1 専用：M5Stack CoreS3 へ書込み、Grove Port C の外部
#  USB-UART から一括採取する。
#
#  このスクリプトは S5 の担当エージェントが**一度も実行していない**。
#    実行はユーザーの承認後に行うこと。実機 run は AXP2101 の再初期化を伴うため
#    原則 2 回しか打てない（S5=#1 / S6=#2）。
#
#  使い方（承認後）:
#      bash esp/boot/flash_and_capture_m5_cores3_s5.sh
#      DRYRUN=1 bash esp/boot/flash_and_capture_m5_cores3_s5.sh   # 触らず点検だけ
#
#  環境変数:
#      DRYRUN=1      … 電源操作・書込み・採取を一切せず、前提条件の点検だけ行う
#      CAPTURE_SEC   … 採取秒数（既定 90）
#      OUT           … 採取先（既定 build/s5-realhw-run1.log）
#
#  ------------------------------------------------------------------------
#  fail-closed の設計（段階1 の事故を繰り返さないため）
#  ------------------------------------------------------------------------
#   1. **MAC 照合**：`esptool read_mac` の実測値が CoreS3 の xx:xx:xx:xx:73:84 と
#      一致しない限り**書込みへ進まない**。
#   2. **ttyACM 番号を使わない**：同じ製品名（USB JTAG/serial debug unit）の別ボードが
#      ハブの別ポートに現れた実績があり、番号は入れ替わる。**MAC を含む by-id パス
#      だけ**を使う（CONTINUATION.md §6）。本スクリプトは by-id パスをリテラルで持ち、
#      存在しなければ即中止する。
#   3. **書込むイメージが「採取したい計装を実際に含んでいるか」を焼く前に検査**する。
#      段階1 では計装がリンクされていないバイナリを焼いて 1 run を無駄にした。
#      ELF 内にマーカ文字列と関数シンボルが在ることを nm/strings で確認する。
#   4. **`Hash of data verified` を 3 イメージぶん確認**できなければ失敗扱いにする。
#   5. **書込み前後に物理電源断**（Acroname USBHub3c port 4）。
#      handover に残る `uhubctl -l 1-5` は陳腐化している。実環境の制御は
#        `python3 ~/bin/usbhub3c_ctl.py {status --json|on N|off N}`（CONTINUATION.md §6）。
#        `uhubctl` はこのホストに導入されていない（`which uhubctl` が空）。
#
#  ------------------------------------------------------------------------
#  触ってはいけない機材（誤操作防止のため明記）
#  ------------------------------------------------------------------------
#   ESP32-C3×2 / C5#1(xx:xx:xx:xx:a7:44) / C5#2(xx:xx:xx:xx:c8:94) /
#   v3.1機(xx:xx:xx:xx:86:a8) / C6 系。本スクリプトはハブの **port 4 のみ**を
#   操作し、他ポートには触れない。
#
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
REPO="$(cd "$REPO/.." && pwd -P)"

#  ---- 対象 DUT（リテラル。変数化して取り違えないこと）--------------------
DUT_MAC="$(dut_mac 7384)"
DUT_PORT="/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(dut_mac_uc 7384)-if00"
HUB_PORT=4

#  ---- 観測用の外部 USB-UART（CP2102 serial 0001・PC 直結＝ハブ電源操作の外）----
#  CoreS3 側は Grove Port C（G18=R / G17=T）。firmware の m5_route_u0txd_portc() が
#  U0TXD を GPIO マトリクスで G17/G18 の両方へ複製するのでどちらの結線でも読める。
#  USJ には依存しない（ハング/リセットで USB ごと落ちる既知欠陥）。
UART_PORT="/dev/serial/by-id/usb-Silicon_Labs_CP2102_USB_to_UART_Bridge_Controller_0001-if00-port0"
UART_BAUD=115200

#  ---- 書込むイメージ（seam-S3 標準レイアウト）----------------------------
BL="$REPO/esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin"
PT="$REPO/esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin"
APP="$REPO/build/seam-s3-m5-uart/xip/app_xip.bin"
ELF="$REPO/build/seam-s3-m5-uart/xip/fmp_xip.elf"

CAPTURE_SEC="${CAPTURE_SEC:-90}"
OUT="${OUT:-$REPO/build/s5-realhw-run1.log}"
#  採取ログの伏字化（秘密がログに焼かれるのを止める。scripts/redact_secrets.sh）
#  repo root は台本冒頭で 1 度だけ解決する。解決できなければ**採取を始めない**。
#    トラップから `|| true` と `>/dev/null 2>&1` を外した（fail-open だった。
#    詳細と失敗経路 2 つは esp/boot/redact_on_exit.sh の冒頭に書いてある）。
. "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"
trap 'redact_on_exit' EXIT
DRYRUN="${DRYRUN:-0}"

PY="$(ls -d "$HOME"/tools/espressif/python_env/idf5.5_py3.*_env/bin/python 2>/dev/null | sort | tail -1)"
TC="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_*/xtensa-esp-elf/bin 2>/dev/null | sort | tail -1)"
HUBCTL="$HOME/bin/usbhub3c_ctl.py"

die() { echo "" >&2; echo "中止: $*" >&2; exit 1; }
say() { echo "[S5] $*"; }

# =========================================================================
#  段階 0：焼く前の点検（DRYRUN でもここまでは必ず走る）
# =========================================================================
say "==== 0. 前提条件の点検（ボードにはまだ触れない）===="

[ -n "$PY" ] || die "esptool 用 python が見つからない"
[ -n "$TC" ] || die "xtensa ツールチェーンが見つからない"
[ -x "$HUBCTL" ] || die "$HUBCTL が無い（ハブ制御ができない）"
for f in "$BL" "$PT" "$APP" "$ELF"; do
    [ -f "$f" ] || die "イメージが無い: $f
  → 先に次を実行すること:
     cmake --preset seam-s3-m5 -B build/seam-s3-m5-uart -DA1_CONSOLE_USJ=OFF
     cmake --build build/seam-s3-m5-uart"
done
say "イメージ: BL=$(basename "$BL") PT=$(basename "$PT") APP=$APP"
say "app_xip.bin sha256 = $(sha256sum "$APP" | cut -d' ' -f1)"

#  ---- (3) 計装が本当にリンクされているか（焼く前に保証する）------------
say "---- 計装の実在検査（段階1 で『入っていないバイナリを焼いて 1 run を捨てた』ため）----"
for sym in m5_unified_collect_ac m5_heap_report m5_sbrk_report m5_putc_now_ext \
           m5_uart_stall_count m5_begin_trace_nenters m5_stub_trace_nsites \
           m5_route_u0txd_portc; do
    "$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -qE " [Tt] ${sym}\$" \
        || die "計装関数が ELF にリンクされていない: $sym"
done
while IFS= read -r s; do
    [ -n "$s" ] || continue
    #  strings(1) は使わない：既定で非 ASCII を区切りとみなすため、日本語を
    #    含むマーカ（[HEAP-M5] high-water(ピーク使用)= 等）が**在るのに無いと
    #    判定される**。実際にこの検査で誤検出した（fail-closed 側に倒れたので
    #    run は消費しなかったが、逆向きに間違えていれば見逃していた）。
    #    ELF を直接バイト列として検索する。
    /usr/bin/grep -aqF "$s" "$ELF" \
        || die "採取マーカ文字列が ELF に無い: $s"
done <<'MARKERS'
==== [AC] S5 collect BEGIN ====
==== [AC] S5 collect END (all items captured) ====
[AC] VERDICT board=PASS_CORES3
[AC] VERDICT board=FALLBACK_ATOMS3LITE
[AC] VERDICT pmic=PASS_AXP2101
[AC] VERDICT imu=PASS_BMI270
[HEAP-M5] high-water(ピーク使用)=
[HEAP-SBRK] high-water(=top)=
*** CPU EXCEPTION *** exccause=
[STUB] first call:
[BEGIN] ->
PT Touch_FT5x06::init
MARKERS
#  13 本の --wrap ラッパ（begin() 段階トレース）が実在すること。
_nw="$("$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -c " T __wrap__Z")"
[ "$_nw" = "13" ] || die "begin-trace の __wrap_ が 13 本でない（実測 $_nw）"
#  UART コンソール構成であること（USJ だと Port C に何も出ない）。
_usj="$("$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -c "usbjtag")"
[ "$_usj" = "0" ] || die "USJ 経路がリンクされている（A1_CONSOLE_USJ=OFF でビルドし直すこと）"
#  未定義参照ゼロ。
_un="$("$TC/xtensa-esp32s3-elf-nm" -u "$ELF" | wc -l)"
[ "$_un" = "0" ] || die "未定義参照が $_un 本ある"
say "計装の実在検査: OK（関数 8 / マーカ文字列 12 / __wrap_ 13 / USJ 0 / 未定義 0）"

#  ---- 観測系（外部 UART アダプタ）が刺さっているか ----------------------
[ -e "$UART_PORT" ] || die "観測用 CP2102(serial 0001) が見つからない: $UART_PORT
  → Grove Port C に外部 USB-UART が接続されているか確認すること。
     ここが無いと**書込みは成功するのにログが 1 行も採れない**（run を捨てる）。"
say "観測系: $UART_PORT ($UART_BAUD bps) OK"

if [ "$DRYRUN" = "1" ]; then
    say "DRYRUN=1 のためここで終了（ボードには一切触れていない）"
    exit 0
fi

# =========================================================================
#  段階 1：物理電源断 → 投入
# =========================================================================
say "==== 1. ハブ port $HUB_PORT を物理電源断 → 再投入 ===="
python3 "$HUBCTL" off "$HUB_PORT" || die "ハブ port $HUB_PORT の電源断に失敗"
sleep 3
python3 "$HUBCTL" on "$HUB_PORT"  || die "ハブ port $HUB_PORT の電源投入に失敗"
#  USB 列挙待ち（bounded）。by-id パスが生えるまで最大 20 秒。
for _i in $(seq 1 40); do
    [ -e "$DUT_PORT" ] && break
    sleep 0.5
done
[ -e "$DUT_PORT" ] || die "DUT の by-id パスが現れない: $DUT_PORT
  （ttyACM 番号での代替は禁止。別ボードを掴む事故が実際に起きている）"
say "DUT 列挙: $DUT_PORT"

# =========================================================================
#  段階 2：MAC 照合（fail-closed）
# =========================================================================
say "==== 2. MAC 照合（期待 $DUT_MAC）===="
MACOUT="$("$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" read_mac 2>&1)"
echo "$MACOUT" | sed 's/^/    /'
echo "$MACOUT" | /usr/bin/grep -qi "MAC: *$DUT_MAC" \
    || die "MAC が一致しない。**書込みを中止した**。
  期待: $DUT_MAC
  → 別のボードを掴んでいる可能性がある。触ってはいけない機材が繋がっていないか確認せよ。"
say "MAC 一致: $DUT_MAC"

# =========================================================================
#  段階 3：書込み（3 イメージを 1 回の esptool 呼出しで）
# =========================================================================
#  段階書込みにしない理由（1-5 の設計判断を踏襲）：CoreS3 は UART ブリッジ無し・
#    USJ 単一ポートで RTS リセット不可。download モード再入 1 回ごとがリスクなので
#    1 回の書込みが最も安全。健全性は Hash verify で担保する。
say "==== 3. 書込み（BL@0x0 / PT@0x8000 / app@0x10000）===="
FLASHLOG="$(mktemp)"
"$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --baud 921600 --after watchdog_reset \
    write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x0     "$BL" \
    0x8000  "$PT" \
    0x10000 "$APP" 2>&1 | tee "$FLASHLOG"
RC=${PIPESTATUS[0]}
[ "$RC" -eq 0 ] || die "esptool write_flash が失敗 (rc=$RC)"
NHASH="$(/usr/bin/grep -c "Hash of data verified" "$FLASHLOG")"
[ "$NHASH" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $NHASH）＝書込みが健全でない"
say "書込み OK（Hash of data verified × $NHASH）"

# =========================================================================
#  段階 4：Grove Port C から採取
# =========================================================================
#  USJ ではなく外部 UART から読む。USB 列挙から独立しているのでリセットを跨いで
#    連続採取でき、ハングしても採取が消えない（段階1 で 11KB → 216KB に改善した経路）。
say "==== 4. Port C から ${CAPTURE_SEC}s 採取 → $OUT ===="
python3 - "$UART_PORT" "$UART_BAUD" "$CAPTURE_SEC" "$OUT" <<'PYEOF'
import serial, sys, time
port, baud, sec, out = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
end = time.time() + sec
buf = b''
ser = None
while time.time() < end:
    if ser is None:
        try:
            ser = serial.Serial(port, baud, timeout=0.2)
        except OSError:
            time.sleep(0.05); continue
    try:
        d = ser.read(4096)
        if d:
            buf += d
    except OSError:
        try: ser.close()
        except Exception: pass
        ser = None; time.sleep(0.05)
if ser is not None:
    try: ser.close()
    except Exception: pass
open(out, 'wb').write(buf)
print("[S5] 採取 %d バイト -> %s" % (len(buf), out))
PYEOF

# =========================================================================
#  段階 5：後始末（ハング後は物理電源断。esptool リセットで「鎮める」ことはしない）
# =========================================================================
say "==== 5. ハブ port $HUB_PORT を物理電源断 ===="
python3 "$HUBCTL" off "$HUB_PORT" || echo "[S5] 電源断に失敗。手動で切ること" >&2

# =========================================================================
#  段階 6：一次判定（AC 表の機械判定できる部分だけ。詳細は S5-realhw-plan.md）
# =========================================================================
say "==== 6. 一次判定 ===="
if ! /usr/bin/grep -aq "S5 collect END (all items captured)" "$OUT"; then
    echo "[S5] 終端マーカ無し＝採取ブロックの途中で止まった（or 採取が届いていない）"
    echo "[S5]   → 最後に出た [BEGIN] -> / [AC] 行が停止位置。S5-realhw-plan.md §5 の分岐へ"
fi
/usr/bin/grep -aE "VERDICT|getBoard=|CPU EXCEPTION|high-water|uart stall=|trace enters=|trace leaves=" "$OUT" \
    | sed 's/\r//' | sed 's/^/    /' || true
say "採取ログ: $OUT"
say "AC 判定表は 非公開作業記録/20260721-m5-stage2/S5-realhw-plan.md §4 を見ること"
