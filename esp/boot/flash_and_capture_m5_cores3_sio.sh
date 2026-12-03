#!/bin/bash
#
#  microSD SIO(3線)プローブ用の実機採取（この PC 専用の派生）。
#  base = flash_and_capture_m5_cores3_s6c.sh。相違点は 2 つだけ:
#
#    (1) 電源制御を全廃した。
#        CoreS3 は**内蔵バッテリで動く**ため、ハブの Vbus を切っても SoC は
#        リセットされない（AXP2101 がバッテリから給電し続ける）。したがって
#        「hub 電源サイクルで cold boot」は**この板では成立しない**。
#        実リセットは元スクリプトと同じく **esptool の `--after watchdog_reset`**
#        （USB-JTAG 経由・バッテリ有無に無関係。S5/S6 で実証済み）で起こす。
#        ⇒ hub_off/hub_on を一切呼ばない＝**DUT 以外のポートに触れる経路が無い**。
#
#    (2) 機材同定を `uhubctl` → `usbhub3c_ctl.py status --json`（read-only）へ。
#        この PC には uhubctl が無く、Acroname USBHub3c を上記 python で読む。
#        同定は情報表示＋sanity のみ。authoritative な fail-closed は段階2 の
#        `esptool read_mac`（by-id パスは MAC を含む）である。
#
#  この PC の現物（2026-07-27 実測。記録より現物）:
#      Acroname USBHub3c 0xF825534A
#        port 5 = CoreS3 DUT  sn=XX:XX:XX:XX:73:84  (USB-JTAG, ttyACM*)
#        port 2 = 30:ED:A0:… 触ってはいけない板 ＋ CP2102N(324cf…)  ← 触れない
#      観測 UART = CP2102 "0001" = ttyUSB0（PC 直結・ハブ外）
#
#  使い方:
#      DRYRUN=1 bash esp/boot/flash_and_capture_m5_cores3_sio.sh   # 触らず点検だけ
#      APP=$PWD/build/m5-sdidf/xip/app_xip.bin ELF=$PWD/build/m5-sdidf/xip/fmp_xip.elf \
#      CAPTURE_SEC=300 OUTDIR=$PWD/build/sio-run \
#      bash esp/boot/flash_and_capture_m5_cores3_sio.sh
#
#  ------------------------------------------------------------------------
#  fail-closed（s6c と同じ作法）
#    1. MAC 照合が一致しない限り書込みへ進まない（esptool read_mac）
#    2. by-id パス（MAC を含む）だけを使う。ttyACM/ttyUSB 番号は使わない
#    3. 焼く前に計装が ELF に実在するか nm / grep -aF で検査（strings は使わない）
#    4. Hash of data verified を 3 イメージぶん確認
#    5. 電源操作をしない（バッテリ動作のため無意味＝他ボード保護は「触らない」で担保）
#    6. パイプの rc は PIPESTATUS[0] で見る
#  ------------------------------------------------------------------------
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/dut_registry.sh"   # 実機 MAC 台帳（dut_mac）
set -u

REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"

DUT_MAC="$(dut_mac 7384)"
DUT_PORT="/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_$(dut_mac_uc 7384)-if00"

UART_PORT="/dev/serial/by-id/usb-Silicon_Labs_CP2102_USB_to_UART_Bridge_Controller_0001-if00-port0"
UART_BAUD=115200

BL="$REPO/esp/boot/seam_s3_lx7/build/bootloader/bootloader.bin"
PT="$REPO/esp/boot/seam_s3_lx7/build/partition_table/partition-table.bin"
APP="${APP:-$REPO/build/m5-sdidf/xip/app_xip.bin}"
ELF="${ELF:-$REPO/build/m5-sdidf/xip/fmp_xip.elf}"

#  SIO プローブは cold boot 不要（SoC リセットで SPI 設定は再現する）。NRUN=1 既定。
NRUN="${NRUN:-1}"
#  120 では [SDIDF] 段に届かない（s6c 実測）。既定 300。
CAPTURE_SEC="${CAPTURE_SEC:-300}"
OUTDIR="${OUTDIR:-$REPO/build/sio}"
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
say() { echo "[SIO] $*"; }

# =========================================================================
#  段階 0：焼く前の点検（DRYRUN でもここまでは必ず走る）
# =========================================================================
say "==== 0. 前提条件の点検（ボードにはまだ触れない）===="

[ -n "$PY" ] || die "esptool 用 python が見つからない"
[ -n "$TC" ] || die "xtensa ツールチェーンが見つからない"

for f in "$BL" "$PT" "$APP" "$ELF"; do
    [ -f "$f" ] || die "イメージが無い: $f"
done
#  codex レビュー指摘（2026-07-27）: APP と ELF は独立に上書き可能で、計装検査は $ELF に
#    対して行うが焼くのは $APP。同一ビルドを強制しないと「計装入り ELF を検査しつつ別物の
#    APP を焼く」＝この実機結果がこの probe 由来だという妥当性が崩れる。両者が同一の xip/
#    ディレクトリ由来であることを検査する（fail-closed）。
if [ "$(cd "$(dirname "$APP")" && pwd -P)" != "$(cd "$(dirname "$ELF")" && pwd -P)" ]; then
    die "APP と ELF が別ディレクトリ由来（同一ビルドの保証が無い）。
  APP=$APP
  ELF=$ELF
  → 同じ <build>/xip/ の app_xip.bin と fmp_xip.elf を渡すこと。"
fi
say "app_xip.bin sha256 = $(sha256sum "$APP" | cut -d' ' -f1)"
say "APP/ELF 同一ビルド確認: $(cd "$(dirname "$APP")" && pwd -P)"

# ---- 機材同定：usbhub3c_ctl.py status --json（read-only。電源は触らない）----
say "---- Acroname USBHub3c の状態（read-only）----"
if [ -x "$HUBCTL" ] || [ -f "$HUBCTL" ]; then
    #  JSON は一時ファイル経由で渡す。`printf ... | python3 - <<'PYEOF'` は
    #    パイプとヒアドキュメントが stdin を奪い合い、ヒアドキュメント（Python
    #    ソース）が勝つため json.load(sys.stdin) が JSON を読めず黙って空を返す
    #    （2026-07-27 に実際に踏んだ。DUT が port5 に在るのに「見えない」と誤報）。
    HUBJSON_F="$(mktemp)"
    python3 "$HUBCTL" status --json >"$HUBJSON_F" 2>/dev/null || : >"$HUBJSON_F"
    if [ -s "$HUBJSON_F" ]; then
        DUTPORT_NUM="$(DUT_MAC="$DUT_MAC" HUBJSON_F="$HUBJSON_F" python3 - <<'PYEOF'
import json, os
mac = os.environ["DUT_MAC"].lower()
try:
    with open(os.environ["HUBJSON_F"]) as fh:
        d = json.load(fh)
except Exception:
    raise SystemExit(0)
def walk(dev):
    if (dev.get("serial") or "").lower() == mac:
        return True
    return any(walk(c) for c in dev.get("children", []))
for p in d.get("ports", []):
    if any(walk(dev) for dev in p.get("devices", [])):
        print(p.get("port"))
        break
PYEOF
)"
        if [ -n "$DUTPORT_NUM" ]; then
            say "DUT($DUT_MAC) は Acroname port $DUTPORT_NUM に在る（read-only 同定）"
        else
            say "DUT が Acroname ツリーに見えない（USB-JTAG 未給電か別ハブ）。段階2 の read_mac が最終判定。"
        fi
        rm -f "$HUBJSON_F"
    else
        rm -f "$HUBJSON_F"
        say "usbhub3c_ctl.py status が読めない。段階2 の read_mac が最終判定。"
    fi
else
    say "usbhub3c_ctl.py が無い。段階2 の read_mac が最終判定。"
fi
say "電源操作はしない（バッテリ動作のため無意味。他ボードに触れる経路も無い）。"

# ---- 計装の実在検査（焼く前に保証する）------------------------------------
say "---- 計装の実在検査 ----"
NMBIN="$TC/xtensa-esp32s3-elf-nm"

#  SIO プローブ本体
"$NMBIN" "$ELF" | /usr/bin/grep -qE " [Tt] __wrap_sdspi_host_do_transaction\$" \
    || die "__wrap_sdspi_host_do_transaction が ELF に無い（SIO 計装が入っていない）"
#  [SDRESP]（README §11）: 応答窓の生 hex dump は start_command の wrap で行う
#    （生バッファは do_transaction のスタックローカルで復帰後は消えるため）。
"$NMBIN" "$ELF" | /usr/bin/grep -qE " [Tt] __wrap_sdspi_host_start_command\$" \
    || die "__wrap_sdspi_host_start_command が ELF に無い（[SDRESP] 計装が入っていない）"
for sym in m5_log_now m5_log_now_u32; do
    "$NMBIN" "$ELF" | /usr/bin/grep -qE " [Tt] ${sym}\$" \
        || die "ログ関数が ELF に無い: $sym"
done
while IFS= read -r s; do
    [ -n "$s" ] || continue
    /usr/bin/grep -aqF "$s" "$ELF" || die "採取マーカ文字列が ELF に無い: $s"
done <<'MARKERS'
[SIO]
[SIO] probe #
[SIO]   SPI_SIO after =
[SDIN] probe #
[SDIN]   spiq 結線元GPIO
[SDIN]   GPIO35 FUN_IE
[SDRESP] probe #
[SDRESP]   rc（0=OK / 0x107=TIMEOUT）=
[SDRESP]   buf[4..7]  ncr@6/r1@7=
[SDLVL] probe #
[SDLVL]   GPIO35 level before __real_（1=High/0=Low）=
[SDLVL]   GPIO35 level after  __real_（1=High/0=Low）=
[SDDMA] probe #
[SDDMA]   length（RX 実書込みバイト数）=
[SDDMA]   owner（0=CPU=RX writeback済 / 1=DMA=未完了）=
[SDW] probe #
[SDW]   SPI_W0(0x60024098・LE:byte0=bit7:0)=
[SDW]   SPI_W4(0x600240a8)=
[SDPWR] AXP2101 SD/TF rail = ALDO4 (reg0x95)
[SDPWR]   i2c_read_ok(0x95 ALDO4 volt)=
[SDPWR]   ALDO4 mV(=code*100+500・3300期待)=
[SDPHASE] probe #
[SDPHASE]   CPOL(ck_idle_edge bit29) after （mode0期待=0）=
[SDPHASE]   CPHA(ck_out_edge bit9) after （mode0期待=0）=
[SDREGS] probe #
[SDREGS]   SPI_USER       (0x60024010)=
[SDREGS]   SPI_CLK_GATE   (0x600240e8)=
[SDREGS]   GPIO_FUNC35_OUT_SEL_CFG(0x600045e0 OUT_SEL[8:0]/OUTINV b9/OENSEL b10/OENINV b11)=
[SDGDMA] probe #
[SDGDMA]   ch0 IN_PERI_SEL (0x6003f048 sel[5:0] 0=SPI2/0x3f=未割当)=
[SDGDMA]   ch4 OUT_PERI_SEL(0x6003f3a8)=
[SDGDMA]     OUT_LINK     (+0x80 addr[19:0]/stop b20/start b21/park b23 LGFX生書き先)=
[GDMAFIX] 復元後 ch0 IN_CONF0（bit4=0 期待）=
[GDMAFIX] 復元後 ch0 IN_PERI_SEL（0=SPI2 期待）=
[SDGFIX]   SPI2 の RX GDMA ch（決め打ちせず実物から取得）=
[SDGFIX]   before IN_CONF0（bit4=MEM_TRANS_EN。1 なら横取り残留）=
[SDGFIX]   after  IN_PERI_SEL（0=SPI2 期待）=
[SDGFIX] VERDICT sdgfix=
MARKERS
say "  SIO/SDIN/SDRESP/SDLVL/SDDMA 計装（__wrap_sdspi + マーカ）が ELF に実在"

#  健全性（s6c と同じ）: 音 off / USJ なし / 未定義 0 / __real_ 未解決 0
_i2s="$("$NMBIN" "$ELF" | /usr/bin/grep -c i2s_channel)"
[ "$_i2s" = "0" ] || die "音が off でない（i2s_channel が $_i2s 本）"
_usj="$("$NMBIN" "$ELF" | /usr/bin/grep -c usbjtag)"
[ "$_usj" = "0" ] || die "USJ 経路がリンクされている（A1_CONSOLE_USJ=OFF で焼き直す）"
_real="$("$NMBIN" "$ELF" | /usr/bin/grep -c ' U __real_')"
[ "$_real" = "0" ] || die "未解決の __real_ が $_real 本（--wrap 名の不一致）"
_un="$("$NMBIN" -u "$ELF" | wc -l)"
[ "$_un" = "0" ] || die "未定義参照が $_un 本ある"
say "計装の実在検査: OK（__wrap_sdspi 1 / [SIO]+[SDIN] マーカ 6 / 音 off / USJ 0 / __real_ 0 / 未定義 0）"

[ -e "$UART_PORT" ] || die "観測用 CP2102(serial 0001) が見つからない: $UART_PORT
  → Grove Port C に外部 USB-UART が接続されているか確認すること。"
say "観測系: $UART_PORT ($UART_BAUD bps) OK"

mkdir -p "$OUTDIR"

if [ "$DRYRUN" = "1" ]; then
    say "DRYRUN=1 のためここで終了（ボードには一切触れていない）"
    exit 0
fi

# =========================================================================
#  段階 1：DUT 列挙の確認（電源は触らない）
# =========================================================================
say "==== 1. DUT の by-id 列挙を確認（電源操作なし）===="
[ -e "$DUT_PORT" ] || die "DUT の by-id パスが現れていない: $DUT_PORT
  （ttyACM 番号での代替は禁止。CoreS3 が port 5 に給電・接続されているか確認）"
say "DUT 列挙: $DUT_PORT"

# =========================================================================
#  段階 2：MAC 照合（fail-closed。authoritative）
# =========================================================================
say "==== 2. MAC 照合（期待 $DUT_MAC）===="
MACOUT="$("$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" read_mac 2>&1)"
echo "$MACOUT" | sed 's/^/    /'
echo "$MACOUT" | /usr/bin/grep -qi "MAC: *$DUT_MAC" \
    || die "MAC が一致しない。**書込みを中止した**。期待: $DUT_MAC"
say "MAC 一致: $DUT_MAC"

# =========================================================================
#  段階 3：書込み（リセットしない）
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
#  段階 4：起動＋採取（watchdog リセットで SoC を起こす。電源サイクルなし）
# =========================================================================
for i in $(seq 1 "$NRUN"); do
    OUT="$OUTDIR/sio-run$i.log"
    say "==== 4-$i. run $i/$NRUN の採取（${CAPTURE_SEC}s）→ $(basename "$OUT") ===="

    READY="$(mktemp -u)"
    python3 - "$UART_PORT" "$UART_BAUD" "$CAPTURE_SEC" "$OUT" "$READY" <<'PYEOF' &
import serial, sys, time
port, baud, sec, out, ready = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4], sys.argv[5]
buf = b''
ser = None
t0 = time.time()
while ser is None and (time.time() - t0) < 20.0:
    try:
        ser = serial.Serial(port, baud, timeout=0.2)
    except OSError:
        time.sleep(0.05)
if ser is None:
    sys.stderr.write("[SIO] シリアルを open できなかった\n")
    sys.exit(1)
ser.reset_input_buffer()
open(ready, 'w').write('ok')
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
print("[SIO] 採取 %d バイト -> %s" % (len(buf), out))
PYEOF
    CAPPID=$!

    for _i in $(seq 1 60); do [ -e "$READY" ] && break; sleep 0.5; done
    [ -e "$READY" ] || { kill "$CAPPID" 2>/dev/null; die "run $i: 採取プロセスが serial を open できなかった
  → この状態でリセットすると頭切れが起きる。**リセットしていない**。"; }
    rm -f "$READY"
    say "  採取プロセスが線を見ている。ここで watchdog リセットする。"

    "$PY" -m esptool --chip esp32s3 --port "$DUT_PORT" --after watchdog_reset flash_id 2>&1 \
        | sed 's/^/    /'
    RSTRC=${PIPESTATUS[0]}
    [ "$RSTRC" -eq 0 ] || die "run $i: リセット用の esptool 呼出しが失敗した (rc=$RSTRC)"

    wait "$CAPPID"
done

# =========================================================================
#  段階 5：一次判定（SIO の観測値だけ機械抽出。解釈は AC が正）
# =========================================================================
say "==== 5. 一次判定（AC は 非公開作業記録/20260727-cores3-sio-probe/README.md）===="
for i in $(seq 1 "$NRUN"); do
    OUT="$OUTDIR/sio-run$i.log"
    [ -f "$OUT" ] || { echo "  run $i: ログが無い"; continue; }
    printf "  run %d: %6d B\n" "$i" "$(stat -c%s "$OUT")"
    #  頭切れ/沈黙の一義化
    printf "      [BOOT] seq=0     : %s\n" "$(/usr/bin/grep -acF '[BOOT]' "$OUT")"
    printf "      board            : %s\n" "$(/usr/bin/grep -aoE '\[AC\] VERDICT board=[A-Z_0-9]+' "$OUT" | head -1)"
    printf "      CPU EXCEPTION    : %s 行（期待 0）\n" "$(/usr/bin/grep -acF 'CPU EXCEPTION' "$OUT")"
    printf "      [SIO] 行         :\n"
    /usr/bin/grep -aF '[SIO]' "$OUT" | sed 's/^/        /' | head -20
    printf "      [SDIN] 行        :\n"
    /usr/bin/grep -aF '[SDIN]' "$OUT" | sed 's/^/        /' | head -40
    printf "      [SDRESP] 行      :\n"
    /usr/bin/grep -aF '[SDRESP]' "$OUT" | sed 's/^/        /' | head -60
    printf "      [SDLVL] 行       :\n"
    /usr/bin/grep -aF '[SDLVL]' "$OUT" | sed 's/^/        /' | head -40
    printf "      [SDDMA] 行       :\n"
    /usr/bin/grep -aF '[SDDMA]' "$OUT" | sed 's/^/        /' | head -60
    printf "      [SDW] 行         :\n"
    /usr/bin/grep -aF '[SDW]' "$OUT" | sed 's/^/        /' | head -60
    printf "      [SDPWR] 行       :\n"
    /usr/bin/grep -aF '[SDPWR]' "$OUT" | sed 's/^/        /' | head -20
    printf "      [SDPHASE] 行     :\n"
    /usr/bin/grep -aF '[SDPHASE]' "$OUT" | sed 's/^/        /' | head -60
done
say "[SIO] SPI_SIO after=1→3線モードで Q線を見ない（最有力・ただし対症療法禁止）"
say "  after=0→SIO はこの件の原因ではない（別の入力経路要因へ）。判定表は AC §3。"
say "[SDIN] spiq 結線元==35 か / FUN_IE==1 か / in_val==1 か で入力側を切り分け。判定表は AC §8。"
say "[SDRESP] 応答窓の生 16B：CMD52 が全 FF／CMD0・CMD8 が全 00／ビットシフト／混在 で機序を切分け。判定表は AC §11。"
say "[SDLVL] CMD8 中に GPIO35=Low→物理側（線/カードが 0 を駆動）／High のまま→捕捉側。判定表は AC §14。"
say "[SDDMA] rx desc: CMD52 で owner=1/length=0 & CMD0-8 で owner=0/length>0→DMA 非対称／両方 owner=0/length>0→MISO 実 0。AC §14。"
say "[SDW] SPI_W0..W4: CMD52 が 0xff 系／CMD0・CMD8 が 0x00→FIFO に 0 が入った＝物理/位相側確定。W が cmd echo のみ→FIFO 経路でない。判定表は AC §16。"
say "[SDPWR] ALDO4 mV: 3300 相当かつ enabled=1→電源説は弱まる／3300 未満 or enabled=0 or i2c_read_ok=0→電源説を支持 or 判定不能。判定表は AC §20。"
say "[SDPHASE] CPOL/CPHA after が両方 0(mode0)→位相は正常／どちらかが 1→位相説。判定表は AC §20。"
