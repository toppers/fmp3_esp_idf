#!/bin/bash
#
#  S6-a（段階2）実機 run 専用：M5Stack CoreS3 へ書込み、Grove Port C の外部
#  USB-UART から一括採取する。
#
#  このスクリプトは S6 準備の担当エージェントが**一度も実行していない**。
#    実行はユーザーの承認後に行うこと。
#
#  S5 版（flash_and_capture_m5_cores3_s5.sh）からの差分は 3 点だけである：
#    (A) **採取窓の頭切れを根治した**（下の「順序の変更」節。S5 の最大の欠陥）
#    (B) 採取マーカを S6-a の集合へ更新（[AC-I2C]/[AC-FT] 改名・[S6A]・[BOOT]）
#    (C) 一次判定に `messages are lost.` の検出を追加（S5 では見落とされていた）
#  他（MAC fail-closed / by-id パスのみ / ELF マーカ実在検査 / Hash verify ×3 /
#  書込み前後の物理電源断）は**そのまま維持**している。
#
#  使い方（承認後）:
#      bash esp/boot/flash_and_capture_m5_cores3_s6a.sh
#      DRYRUN=1 bash esp/boot/flash_and_capture_m5_cores3_s6a.sh   # 触らず点検だけ
#
#  環境変数:
#      DRYRUN=1      … 電源操作・書込み・採取を一切せず、前提条件の点検だけ行う
#      CAPTURE_SEC   … 採取秒数（既定 210。内訳は下の「採取時間の見積り」）
#      OUT           … 採取先（既定 build/s6a-realhw.log）
#
#  ------------------------------------------------------------------------
#  (A) 順序の変更 — 採取窓の頭切れの根治
#  ------------------------------------------------------------------------
#  【S5 で実測された欠陥】採取ログ 4,350 行の **1 行目が `[HB] #0x00000001`** で、
#    firmware が最初に出す `==== [NOW] main_task 開始 …` 以下が丸ごと落ちていた
#    （非公開作業記録/20260721-m5-stage2/S5-analysis.md §7-1）。
#  【原因】S5 は
#      esptool write_flash --after watchdog_reset   ← ここでチップが走り出す
#      …python を起動して serial を open…           ← ホストが見始めるのはこの後
#    という順序だった。UART はホストが open するまでバッファされないので、
#    その間の出力は**物理的に失われる**。
#  【本スクリプトの順序】
#      1. write_flash --after no_reset      … 書込みだけ（チップは download モードのまま）
#      2. 採取プロセスを**先に**起動し、serial が open できたことを確認する
#      3. そのあとで esptool でリセット（--after watchdog_reset）
#    ⇒ **ホストが線を見ている状態でチップが起動する**。
#  firmware 側にも緩和策（通番つき `[BOOT] … seq=` を 3 秒間繰返す）を入れてある。
#    これにより「seq=0 から在るか」でこの根治が効いたかを**ログから判定できる**。
#    S5-analysis §1-D の教訓：判別子は「成功 run でも出ない行」であってはならない。
#      [BOOT] 行は必ず出る側にある（無条件・最初期）。
#
#  ------------------------------------------------------------------------
#  触ってはいけない機材（誤操作防止のため明記）
#  ------------------------------------------------------------------------
#   ESP32-C3×2 / C5#1(xx:xx:xx:xx:a7:44) / C5#2(xx:xx:xx:xx:c8:94) /
#   v3.1機(xx:xx:xx:xx:86:a8) / C6 系。本スクリプトはハブの **port 4 のみ**を
#   操作し、他ポートには触れない。
#  AXP2101 への独自レジスタ書込みは firmware 側でも一切していない（read-only）。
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
UART_PORT="/dev/serial/by-id/usb-Silicon_Labs_CP2102_USB_to_UART_Bridge_Controller_0001-if00-port0"
UART_BAUD=115200

#  ---- 書込むイメージ（seam-S3 標準レイアウト）----------------------------
BL="$REPO/esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin"
PT="$REPO/esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin"
APP="$REPO/build/seam-s3-m5-uart/xip/app_xip.bin"
ELF="$REPO/build/seam-s3-m5-uart/xip/fmp_xip.elf"

#  ---- 採取時間の見積り（実測値から）--------------------------------------
#    [BOOT] マーカ 3s ＋ USJ 起動待ち ~2.6s ＋ [PC-INT] ビジーウェイト 4s ＋
#    段階1 の 60s liveness ＋ M5.begin()/AC 収集（S5 実測 ~4s）＋
#    S6-a の 60s 生存ループ ＝ 概算 134s。余裕を見て 210s。
CAPTURE_SEC="${CAPTURE_SEC:-210}"
OUT="${OUT:-$REPO/build/s6a-realhw.log}"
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
say() { echo "[S6a] $*"; }

# =========================================================================
#  段階 0：焼く前の点検（DRYRUN でもここまでは必ず走る）
# =========================================================================
say "==== 0. 前提条件の点検（ボードにはまだ触れない）===="

[ -n "$PY" ] || die "esptool 用 python が見つからない"
[ -n "$TC" ] || die "xtensa ツールチェーンが見つからない"
[ -x "$HUBCTL" ] || die "$HUBCTL が無い（ハブ制御ができない）"
for f in "$BL" "$PT" "$APP" "$ELF"; do
    [ -f "$f" ] || die "イメージが無い: $f
  → 先に次を実行すること（1 行）:
     PATH=\"\$HOME/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin:\$PATH\" SOURCE_DATE_EPOCH=1500000000 LC_ALL=en_US.UTF-8 cmake --preset seam-s3-m5 -B build/seam-s3-m5-uart -DA1_CONSOLE_USJ=OFF && cmake --build build/seam-s3-m5-uart"
done
say "イメージ: BL=$(basename "$BL") PT=$(basename "$PT") APP=$APP"
say "app_xip.bin sha256 = $(sha256sum "$APP" | cut -d' ' -f1)"

#  ---- 計装が本当にリンクされているか（焼く前に保証する）------------------
say "---- 計装の実在検査（段階1 で『入っていないバイナリを焼いて 1 run を捨てた』ため）----"
for sym in m5_unified_collect_ac m5_unified_draw_s6a m5_heap_report m5_sbrk_report \
           m5_putc_now_ext m5_uart_stall_count m5_begin_trace_nenters \
           m5_stub_trace_nsites m5_route_u0txd_portc; do
    "$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -qE " [Tt] ${sym}\$" \
        || die "計装関数が ELF にリンクされていない: $sym
  → m5_unified_draw_s6a が無いなら M5U_S6A_DRAW=OFF でビルドされている（S6-a の本体が無い）"
done
while IFS= read -r s; do
    [ -n "$s" ] || continue
    #  strings(1) は使わない：既定で非 ASCII を区切りとみなすため、日本語を
    #    含むマーカが**在るのに無いと判定される**。2026-07-21 に本 ELF で実演済み
    #    （`[S6A] 静止画の描画完了…` 等 6 本を strings は取りこぼし、grep -aF は拾う）。
    /usr/bin/grep -aqF "$s" "$ELF" \
        || die "採取マーカ文字列が ELF に無い: $s"
done <<'MARKERS'
==== [BOOT] m5 app alive seq=
==== [CFG] M5_DIAG_VERBOSE=0 M5_DIAG_STAGE1=0 ====
==== [AC] S5 collect BEGIN ====
==== [AC] S5 collect END (all items captured) ====
[AC] VERDICT board=PASS_CORES3
[AC] VERDICT board=FALLBACK_ATOMS3LITE
[AC] VERDICT pmic=PASS_AXP2101
[AC] VERDICT imu=PASS_BMI270
[AC-I2C] 0x38 FT6336  ack=
[AC-FT] 0xA8 VENDID=
[HEAP-M5] high-water(ピーク使用)=
[HEAP-SBRK] high-water(=top)=
*** CPU EXCEPTION *** exccause=
[STUB] first call:
[BEGIN] ->
PT Touch_FT5x06::init
[HB] alive #
==== [S6A] 描画の非退行チェック開始（M5.begin() の後・M5.Display）====
[S6A] 封鎖前 dma_channel(3=AUTO)=
[S6A] 静止画の描画完了（endWrite まで到達）
[S6A] 60 秒生存ループ開始（画面カウンタ 10s 刻み）
[S6A] beat=
[S6A] SKIPPED: パネル未検出（width/height=0）＝実機なら異常
==== [S6A] 描画の非退行チェック完了（60s 完走・例外なし）====
S6a: M5Unified M5.begin() OK
FMP3 on CoreS3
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
#  観測系の修復が効いた構成であることの確認（両スイッチとも既定 OFF のはず）。
#    ここは「[RECAP] 等の文字列が ELF に無いこと」で検査しては**いけない**。
#      M5_DIAG_STAGE1 が止めるのは m5_log() の中身であって、呼出し側の文字列
#      リテラルは .rodata に残るからである（2026-07-21 に実際に誤検査を書いた）。
#      firmware が自己申告する [CFG] 行を**完全一致**で照合する。
if ! /usr/bin/grep -aqF "==== [CFG] M5_DIAG_VERBOSE=0 M5_DIAG_STAGE1=0 ====" "$ELF"; then
    echo "  ELF が申告している構成:" >&2
    /usr/bin/grep -ao "==== \[CFG\] [^=]*=. [^=]*=. ====" "$ELF" | sed 's/^/    /' >&2
    die "診断スイッチが OFF でないビルドである（ログが 5 倍になり混線も戻る）。
  → -DM5_DIAG_VERBOSE=OFF -DM5_DIAG_STAGE1=OFF（いずれも既定）でビルドし直すこと。"
fi
say "計装の実在検査: OK（関数 9 / マーカ文字列 24 / __wrap_ 13 / USJ 0 / 未定義 0 / [CFG] 診断 OFF）"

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
#  段階 3：書込み（--after no_reset＝まだ走らせない）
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
[ "$NHASH" -ge 3 ] || die "Hash of data verified が 3 回未満（実測 $NHASH）＝書込みが健全でない"
say "書込み OK（Hash of data verified × $NHASH）／チップはまだ起動していない"

# =========================================================================
#  段階 4：採取を先に開始 → それからリセット（頭切れの根治）
# =========================================================================
say "==== 4a. Port C の採取を先に開始する（${CAPTURE_SEC}s）===="
READY="$(mktemp -u)"
python3 - "$UART_PORT" "$UART_BAUD" "$CAPTURE_SEC" "$OUT" "$READY" <<'PYEOF' &
import serial, sys, time, os
port, baud, sec, out, ready = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4], sys.argv[5]
buf = b''
ser = None
#  open できるまでは時計を始めない。open 前に「採取中」と言ってはならない。
t0 = time.time()
while ser is None and (time.time() - t0) < 20.0:
    try:
        ser = serial.Serial(port, baud, timeout=0.2)
    except OSError:
        time.sleep(0.05)
if ser is None:
    sys.stderr.write("[S6a] シリアルを open できなかった\n")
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
print("[S6a] 採取 %d バイト -> %s" % (len(buf), out))
PYEOF
CAPPID=$!

#  採取側が本当に open したことを確認してから起動させる（合図待ち・bounded）。
for _i in $(seq 1 60); do
    [ -e "$READY" ] && break
    sleep 0.5
done
[ -e "$READY" ] || { kill "$CAPPID" 2>/dev/null; die "採取プロセスが serial を open できなかった
  → この状態でリセットすると S5 と同じ頭切れが起きる。**リセットしていない**。"; }
rm -f "$READY"
say "採取プロセスが線を見ている（open 済み）。ここでリセットする。"

say "==== 4b. リセットしてアプリを起動（--after watchdog_reset）===="
#  A-6 是正（2026-07-21 ブランチレビュー）：`| sed ... || die` は **sed の rc しか
#    見ない**ので esptool の失敗が握り潰される（sed はほぼ常に 0 を返す）。
#    上の write_flash と同じ PIPESTATUS[0] 検査に揃える。リセットが実際には
#    発行されていないのに採取だけ進むと、「沈黙」を誤読して 1 run を捨てる。
"$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --after watchdog_reset flash_id 2>&1 \
    | sed 's/^/    /'
RSTRC=${PIPESTATUS[0]}
[ "$RSTRC" -eq 0 ] || die "リセット用の esptool 呼出しが失敗した (rc=$RSTRC)"

say "==== 4c. 採取の完了を待つ ===="
wait "$CAPPID"

# =========================================================================
#  段階 5：後始末（ハング後は物理電源断）
# =========================================================================
say "==== 5. ハブ port $HUB_PORT を物理電源断 ===="
python3 "$HUBCTL" off "$HUB_PORT" || echo "[S6a] 電源断に失敗。手動で切ること" >&2

# =========================================================================
#  段階 6：一次判定（機械判定できる部分だけ。AC 表は S6a-plan.md §1）
# =========================================================================
say "==== 6. 一次判定 ===="
[ -s "$OUT" ] || die "採取ログが空である（$OUT）"

#  (i) 頭切れの検査 — 根治が効いたか。seq=0 から在れば無欠。
if /usr/bin/grep -aqF "[BOOT] m5 app alive seq=0x00000000" "$OUT"; then
    echo "    ログ先頭: OK（[BOOT] seq=0 から在る＝採取窓の頭切れ無し）"
else
    _first="$(/usr/bin/grep -aoF -m1 "m5 app alive seq=0x000000" "$OUT" >/dev/null && \
              /usr/bin/grep -a -m1 -o "\[BOOT\] m5 app alive seq=0x[0-9a-f]*" "$OUT" || echo '(1本も無し)')"
    echo "    ログ先頭: 頭切れあり。最初に届いた [BOOT] = $_first"
    echo "      → seq の値が落ちた本数（× 250ms）。1 本も無ければ 3 秒以上落ちている。"
fi

#  (ii) syslog 経路の喪失（S5 で見落とされた。uart stall=0 はこれを検出しない）
_lost="$(/usr/bin/grep -ac "messages are lost." "$OUT")"
if [ "$_lost" = "0" ]; then
    echo "    syslog 喪失: OK（'messages are lost.' 0 件）"
else
    echo "    syslog 喪失: $_lost 箇所で発生している。該当行:"
    /usr/bin/grep -an "messages are lost." "$OUT" | sed 's/^/      /'
    echo "      → 判定に使う [BEGIN]/[AC]/[AC-I2C]/[AC-FT]/[STUB]/[S6A] は syslog 経路に"
    echo "        乗っていないので結論は変わらないが、失われた区間は必ず記録すること。"
fi

#  (iii) 終端マーカ
for m in "==== [AC] S5 collect END (all items captured) ====" \
         "==== [S6A] 描画の非退行チェック完了（60s 完走・例外なし）====" ; do
    if /usr/bin/grep -aqF "$m" "$OUT"; then
        echo "    終端マーカ OK: $m"
    else
        echo "    終端マーカ無し: $m"
        echo "      → 最後に出た [BEGIN] -> / [AC] / [S6A] 行が停止位置。S6a-plan.md §4 の分岐へ"
    fi
done

#  (iv) 主要な値の抜き出し
echo "    ---- 主要な値 ----"
/usr/bin/grep -aE "VERDICT|getBoard=|CPU EXCEPTION|high-water|uart stall=|trace enters=|trace leaves=|Display\.(width|height)=|\[S6A\]|\[AC-FT\]" "$OUT" \
    | sed 's/\r//' | sed 's/^/      /' || true

say "採取ログ: $OUT"
say "目視の AC（画面に何が出ていれば PASS か）は"
say "  非公開作業記録/20260721-m5-stage2/S6a-plan.md §1 を見ること。"
say "  ログだけでは描画が出たかは**原理的に判らない**（S5-analysis §8-8）。"
