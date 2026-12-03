#!/bin/bash
#
#  S6-b（段階2）実機 run 専用：M5Stack CoreS3 へ書込み、Grove Port C の外部
#  USB-UART から一括採取する。**静電タッチ（FT6336）が実際に座標を返すか**を
#  「触らない窓（NC）」と「触る窓（PC）」を run 内に併置して確かめる。
#
#  このスクリプトは S6-b 準備の担当エージェントが**一度も実行していない**。
#    実行はユーザーの承認後に行うこと。
#
#  S6-a 版（flash_and_capture_m5_cores3_s6a.sh）からの差分は 4 点だけである：
#    (A) 焼くイメージが build/seam-s3-m5-s6b（S6A_DRAW=OFF / S6B_TOUCH=ON）
#    (B) 採取マーカを S6-b の集合へ更新（[S6B] 窓マーカ・VERDICT トークン）
#    (C) **fail-closed ガードを 2 本追加**：
#          ・m5_unified_draw_s6a が**在ったら中止**（S6-a の 60 秒ループが
#            重なると run が 60 秒延び、下の時系列（§使い方）が全部ずれる）
#          ・NC-FAKE ビルド（合成タッチ注入）のマーカが**在ったら中止**
#            （検証用ビルドを実機へ焼くと「タッチが動いた」の偽陽性になる）
#    (D) 一次判定に窓ごとの集計表（awk）と [S6B] VERDICT の抜き出しを追加
#  他（MAC fail-closed / by-id パスのみ / ELF マーカ実在検査 / Hash verify ×3 /
#  採取プロセスを先に起動してからリセット（頭切れ根治）/ 書込み前後の物理電源断）は
#  **そのまま維持**している。
#
#  ------------------------------------------------------------------------
#  使い方（承認後）— ユーザーの操作は「画面の指示に従って触る」だけ
#  ------------------------------------------------------------------------
#      bash esp/boot/flash_and_capture_m5_cores3_s6b.sh
#      DRYRUN=1 bash esp/boot/flash_and_capture_m5_cores3_s6b.sh   # 触らず点検だけ
#
#  時系列（リセット＝「4b」の行が出た時刻を t=0 とする。実測 S6-a run の
#    [HB] alive 通番から算出：S6-a の 60 秒ループは t≈70s に始まっていた）:
#
#      t=  0 〜  70s   起動・段階1 の描画と 60 秒 liveness・M5.begin()
#                      → **何もしない。画面に触らない。**
#      t= 70 〜  90s   画面に赤い大文字 "DO NOT TOUCH"
#                      → **触らない**（これが negative control。触ると FAIL する）
#      t= 90 〜 115s   画面に緑の大文字 "TOUCH 1/3" ＋ 左上に四角い的
#                      → **的を指で数回タップする**
#      t=115 〜 140s   "TOUCH 2/3" ＋ 中央の的  → **的をタップ**
#      t=140 〜 165s   "TOUCH 3/3" ＋ 右下の的  → **的をタップ**
#      t=165 〜 180s   赤い大文字 "DO NOT TOUCH" → **触らない**（後置 NC）
#      t=181           画面に "S6b DONE"
#
#    各窓の左下に残り秒数のカウントダウンが出るので、時計は要らない。
#    触る窓で的を外しても FAIL にはならない（座標の順序判定 xyorder が
#      NA/FAIL になるだけで、タッチ本体の判定は「押下が出たか」で決まる）。
#      ただし的の中を触ってもらえると位置対応まで判定できる。
#
#  環境変数:
#      DRYRUN=1      … 電源操作・書込み・採取を一切せず、前提条件の点検だけ行う
#      CAPTURE_SEC   … 採取秒数（既定 220 = 181s + 余裕）
#      OUT           … 採取先（既定 build/s6b-realhw.log）
#
#  ------------------------------------------------------------------------
#  触ってはいけない機材（誤操作防止のため明記）
#  ------------------------------------------------------------------------
#   ESP32-C3×2 / C5#1(xx:xx:xx:xx:a7:44) / C5#2(xx:xx:xx:xx:c8:94) /
#   v3.1機(xx:xx:xx:xx:86:a8) / C6 系。本スクリプトはハブの **port 4 のみ**を
#   操作し、他ポートには触れない。
#  AXP2101 への独自レジスタ書込みは firmware 側でも一切していない（read-only）。
#    FT6336 への書込みは M5GFX の Touch_FT5x06::_check_init() が行う既定動作のみで、
#    本 run が追加した書込みは無い（submodule 無改変）。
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
#  S6B_BUILD は **negative control 用の差替え口**（既定＝本番のビルド）。
#    DRYRUN=1 S6B_BUILD=<わざと壊したビルド> で「ガードが本当に中止するか」を
#    ボードに触れずに実演できる（S6b-plan.md §4-1 の NC-1/2/3/5）。
S6B_BUILD="${S6B_BUILD:-$REPO/build/seam-s3-m5-s6b}"
APP="$S6B_BUILD/xip/app_xip.bin"
ELF="$S6B_BUILD/xip/fmp_xip.elf"

BUILDCMD='PATH="$HOME/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin:$PATH" SOURCE_DATE_EPOCH=1500000000 LC_ALL=en_US.UTF-8 cmake --preset seam-s3-m5 -B build/seam-s3-m5-s6b -DA1_CONSOLE_USJ=OFF -DM5U_S6A_DRAW=OFF -DM5U_S6B_TOUCH=ON && PATH="$HOME/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_20260121/xtensa-esp-elf/bin:$PATH" SOURCE_DATE_EPOCH=1500000000 LC_ALL=en_US.UTF-8 cmake --build build/seam-s3-m5-s6b'

CAPTURE_SEC="${CAPTURE_SEC:-220}"
OUT="${OUT:-$REPO/build/s6b-realhw.log}"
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
say() { echo "[S6b] $*"; }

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
     $BUILDCMD"
done
say "イメージ: BL=$(basename "$BL") PT=$(basename "$PT") APP=$APP"
say "app_xip.bin sha256 = $(sha256sum "$APP" | cut -d' ' -f1)"

#  ---- 計装が本当にリンクされているか（焼く前に保証する）------------------
say "---- 計装の実在検査（段階1 で『入っていないバイナリを焼いて 1 run を捨てた』ため）----"
for sym in m5_unified_touch_s6b m5_unified_collect_ac m5_heap_report m5_sbrk_report \
           m5_putc_now_ext m5_uart_stall_count m5_begin_trace_nenters \
           m5_stub_trace_nsites m5_route_u0txd_portc; do
    "$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -qE " [Tt] ${sym}\$" \
        || die "計装関数が ELF にリンクされていない: $sym
  → m5_unified_touch_s6b が無いなら M5U_S6B_TOUCH=OFF でビルドされている（S6-b の本体が無い）"
done

#  fail-closed ガード (1)：S6-a の 60 秒ループが**混ざっていない**こと。
#    混ざると run が 60 秒延び、本ファイル冒頭の時系列（ユーザーがいつ触るか）が
#    全部ずれる＝人が触るタイミングを外して偽 FAIL になる。
if "$TC/xtensa-esp32s3-elf-nm" "$ELF" | /usr/bin/grep -qE " T m5_unified_draw_s6a\$"; then
    die "S6-a の描画ループ（m5_unified_draw_s6a）がリンクされている。
  → S6-b は -DM5U_S6A_DRAW=OFF でビルドすること。混在すると窓の開く時刻が 60 秒ずれ、
     ユーザーが『触ってください』の窓を丸ごと外す。"
fi

#  fail-closed ガード (2)：NC 用の「合成タッチ注入」ビルドを実機へ焼かない。
#    これを焼くと**触っていなくても押下が出る**＝「タッチが動いた」の偽陽性になる。
if /usr/bin/grep -aqF "[S6B] NC-FAKE-BUILD" "$ELF"; then
    die "NC-FAKE（合成タッチ注入）ビルドである。**実機へ焼いてはならない**。
  → -DM5U_S6B_NC_FAKE=OFF（既定）でビルドし直すこと。"
fi

while IFS= read -r s; do
    [ -n "$s" ] || continue
    #  strings(1) は使わない：既定で非 ASCII を区切りとみなすため、日本語を
    #    含むマーカが**在るのに無いと判定される**。2026-07-21 に本 ELF でも再実演
    #    （`==== [S6B] 判定サマリ ====` を strings は 0 件、grep -aF は 1 件）。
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
*** CPU EXCEPTION *** exccause=
[STUB] first call:
[BEGIN] ->
PT Touch_FT5x06::init
[HB] alive #
==== [S6B] タッチ実操作チェック開始（NC 窓と PC 窓を run 内に併置）====
[S6B] Touch.isEnabled=
[S6B] NODRAW: パネル未検出（QEMU 等）＝描画は飛ばしポーリングのみ行う
[S6B] 封鎖前 dma_channel=
[S6B] 封鎖後 dma_channel(期待0)=
==== [S6B] WINDOW 0 : DO NOT TOUCH (NC-pre) ====
==== [S6B] WINDOW 1 : TOUCH upper-left (PC) ====
==== [S6B] WINDOW 2 : TOUCH center (PC) ====
==== [S6B] WINDOW 3 : TOUCH lower-right (PC) ====
==== [S6B] WINDOW 4 : DO NOT TOUCH (NC-post) ====
[S6B]   PRESS xy(x<<16|y)=
[S6B]   PRESS raw       =
[S6B]   presses        =
[S6B]   int_low(GPIO21)=
[S6B]   oob(画面外)    =
[S6B]   （押下ゼロにつき座標統計なし）
==== [S6B] 判定サマリ ====
[S6B] VERDICT touch=PASS_NC_CLEAN_PC_GOT
[S6B] VERDICT touch=FAIL_NC_DIRTY
[S6B] VERDICT touch=FAIL_PC_NO_TOUCH
[S6B] VERDICT touch=FAIL_BOTH
[S6B] VERDICT range=PASS_IN_SCREEN
[S6B] VERDICT range=FAIL_OUT_OF_RANGE
[S6B] VERDICT xyorder=PASS_TOPLEFT_LT_BOTTOMRIGHT
[S6B] VERDICT xyorder=FAIL_ORDER_BROKEN
[S6B] VERDICT xyorder=NA_NO_SAMPLES
==== [S6B] タッチ実操作チェック完了（全窓完走・例外なし）====
DO NOT TOUCH
TOUCH 1/3
TOUCH 2/3
TOUCH 3/3
S6b DONE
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
say "計装の実在検査: OK（関数 9 / マーカ文字列 48 / __wrap_ 13 / USJ 0 / 未定義 0 /"
say "  [CFG] 診断 OFF / S6-a 不在 / NC-FAKE 不在）"

#  ---- 観測系（外部 UART アダプタ）が刺さっているか ----------------------
[ -e "$UART_PORT" ] || die "観測用 CP2102(serial 0001) が見つからない: $UART_PORT
  → Grove Port C に外部 USB-UART が接続されているか確認すること。
     ここが無いと**書込みは成功するのにログが 1 行も採れない**（run を捨てる）。"
say "観測系: $UART_PORT ($UART_BAUD bps) OK"

cat <<'TIMELINE'

  ==========================================================================
   ユーザーの操作（リセット直後を t=0 とする。画面のカウントダウンに従えばよい）
  ==========================================================================
     t=  0〜 70s  何もしない（起動・段階1 の 60 秒 liveness・M5.begin()）
     t= 70〜 90s  赤 "DO NOT TOUCH"   → 触らない（negative control）
     t= 90〜115s  緑 "TOUCH 1/3" 左上の的  → 的を数回タップ
     t=115〜140s  緑 "TOUCH 2/3" 中央の的  → 的を数回タップ
     t=140〜165s  緑 "TOUCH 3/3" 右下の的  → 的を数回タップ
     t=165〜180s  赤 "DO NOT TOUCH"   → 触らない（後置 negative control）
     t=181        "S6b DONE"
   触った所に緑の点が描かれる。点が出るかも見ておくこと（目視 AC）。
  ==========================================================================

TIMELINE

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
#  段階 4：採取を先に開始 → それからリセット（頭切れの根治・S6-a と同じ）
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
    sys.stderr.write("[S6b] シリアルを open できなかった\n")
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
print("[S6b] 採取 %d バイト -> %s" % (len(buf), out))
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

say ""
say " ここから t=0。約 70 秒後に画面へ 'DO NOT TOUCH' が出る。画面を見ていること。 "
say ""

say "==== 4b. リセットしてアプリを起動（--after watchdog_reset）===="
#  A-6 是正（2026-07-21 ブランチレビュー）：`| sed ... || die` は **sed の rc しか
#    見ない**ので esptool の失敗が握り潰される（sed はほぼ常に 0 を返す）。
#    上の write_flash と同じ PIPESTATUS[0] 検査に揃える。リセットが実際には
#    発行されていないのに採取だけ進むと、「沈黙」を誤読して 1 run を捨てる。
"$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --after watchdog_reset flash_id 2>&1 \
    | sed 's/^/    /'
RSTRC=${PIPESTATUS[0]}
[ "$RSTRC" -eq 0 ] || die "リセット用の esptool 呼出しが失敗した (rc=$RSTRC)"

say "==== 4c. 採取の完了を待つ（${CAPTURE_SEC}s）===="
wait "$CAPPID"

# =========================================================================
#  段階 5：後始末（ハング後は物理電源断）
# =========================================================================
say "==== 5. ハブ port $HUB_PORT を物理電源断 ===="
python3 "$HUBCTL" off "$HUB_PORT" || echo "[S6b] 電源断に失敗。手動で切ること" >&2

# =========================================================================
#  段階 6：一次判定（機械判定できる部分だけ。AC 表は S6b-plan.md §1）
# =========================================================================
say "==== 6. 一次判定 ===="
[ -s "$OUT" ] || die "採取ログが空である（$OUT）"

#  (i) 頭切れの検査 — 根治が効いたか。seq=0 から在れば無欠。
if /usr/bin/grep -aqF "[BOOT] m5 app alive seq=0x00000000" "$OUT"; then
    echo "    ログ先頭: OK（[BOOT] seq=0 から在る＝採取窓の頭切れ無し）"
else
    _first="$(/usr/bin/grep -a -m1 -o "\[BOOT\] m5 app alive seq=0x[0-9a-f]*" "$OUT" || echo '(1本も無し)')"
    echo "    ログ先頭: 頭切れあり。最初に届いた [BOOT] = $_first"
fi

#  (ii) syslog 経路の喪失（uart stall=0 はこれを検出しない）
_lost="$(/usr/bin/grep -ac "messages are lost." "$OUT")"
if [ "$_lost" = "0" ]; then
    echo "    syslog 喪失: OK（'messages are lost.' 0 件）"
else
    echo "    syslog 喪失: $_lost 箇所。該当行:"
    /usr/bin/grep -an "messages are lost." "$OUT" | sed 's/^/      /'
fi

#  (iii) 例外
_exc="$(/usr/bin/grep -acE "CPU EXCEPTION|exccause|ABORT|panic|PANIC" "$OUT")"
echo "    例外行: $_exc 件（期待 0）"

#  (iv) 終端マーカ
for m in "==== [AC] S5 collect END (all items captured) ====" \
         "==== [S6B] タッチ実操作チェック完了（全窓完走・例外なし）====" ; do
    if /usr/bin/grep -aqF "$m" "$OUT"; then
        echo "    終端マーカ OK: $m"
    else
        echo "    終端マーカ無し: $m"
        echo "      → 最後に出た [S6B] 行が停止位置。S6b-plan.md §5 の分岐へ"
    fi
done

#  (v) NC-FAKE が走っていないこと（焼く前に止めているが二重に確認する）
if /usr/bin/grep -aqF "NC-FAKE-BUILD" "$OUT"; then
    echo "    このログは NC-FAKE ビルドのものである。タッチの判定に使ってはならない。"
fi

#  (vi) 窓ごとの集計表（awk：WINDOW ヘッダで区切って値を並べ替える）
echo "    ---- 窓ごとの集計 ----"
#  ここの awk は「壊れていても同じ顔をする」典型なので、書いた直後に
#    QEMU の実出力（s6b / s6b-fake の 2 本）へ流して**値が本当に読めること**を
#    確認してある（S6b-plan.md §4-2）。`/usr/bin/awk` は mawk で
#    **strtonum() を持たない**（最初の版はこれで黙って壊れていた）。自前で 16 進を解く。
sed 's/\r//' "$OUT" | /usr/bin/awk '
function hx(s,   m,i,c,d,v) {
  if (match(s, /0x[0-9a-fA-F]+/) == 0) { return -1 }
  s = substr(s, RSTART + 2, RLENGTH - 2); v = 0
  for (i = 1; i <= length(s); i++) {
    c = tolower(substr(s, i, 1)); d = index("0123456789abcdef", c) - 1
    if (d < 0) { return -1 }
    v = v * 16 + d
  }
  return v
}
/^==== \[S6B\] WINDOW /            { win=$4+0; seen[win]=1; next }
/^\[S6B\]   expect_touch/          { e[win]=hx($0) }
/^\[S6B\]   polls /                { p[win]=hx($0) }
/^\[S6B\]   presses /              { pr[win]=hx($0) }
/^\[S6B\]   releases /             { rl[win]=hx($0) }
/^\[S6B\]   pressed_polls /        { pp[win]=hx($0) }
/^\[S6B\]   int_low/               { il[win]=hx($0) }
/^\[S6B\]   oob/                   { ob[win]=hx($0) }
/^\[S6B\]   avg /                  { v=hx($0); ax[win]=int(v/65536); ay[win]=v%65536 }
END {
  printf("      %-4s %-6s %6s %8s %9s %10s %6s %8s\n",
         "win","kind","polls","presses","pressed","int_low","oob","avg(x,y)")
  for (i=0;i<5;i++) {
    if (!seen[i]) { printf("      %-4d この窓のブロックがログに無い（途中で停止）\n", i); continue }
    k = (e[i]==1) ? "PC" : "NC"
    a = (pr[i]>0) ? sprintf("(%d,%d)", ax[i], ay[i]) : "-"
    printf("      %-4d %-6s %6d %8d %9d %10d %6d %8s\n",
           i, k, p[i], pr[i], pp[i], il[i], ob[i], a)
  }
}'

#  (vii) firmware が出した verdict トークン（これが一次判定の本体）
echo "    ---- [S6B] VERDICT ----"
/usr/bin/grep -aE "\[S6B\] VERDICT|\[S6B\] NC 窓|\[S6B\] PC 窓|\[S6B\] 画面外" "$OUT" \
    | sed 's/\r//' | sed 's/^/      /' || true

#  (viii) 非退行（S5/S6-a の AC が壊れていないこと）
echo "    ---- 非退行（S5/S6-a 由来）----"
/usr/bin/grep -aE "\[AC\] VERDICT|Display\.(width|height)=|\[AC-FT\]|uart stall|trace (enters|leaves)|PT Touch_FT5x06::init" "$OUT" \
    | sed 's/\r//' | sed 's/^/      /' || true

say "採取ログ: $OUT"
say "AC 表（何が PASS で何が FAIL か）は"
say "  非公開作業記録/20260721-m5-stage2/S6b-plan.md §1 を見ること。"
