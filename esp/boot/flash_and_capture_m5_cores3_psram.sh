#!/bin/bash
#
#  PSRAM（カーネル起動前 init）用の実機採取（2026-07-28 新規）。
#  base = flash_and_capture_m5_cores3_sio.sh（元ファイルは 1 行も変更していない）。
#  元との相違は **2 箇所だけ**:
#    (i)  既定 APP/ELF/OUTDIR を build/m5-psram / build/psram へ
#    (ii) 「計装の実在検査」ブロックを **PSRAM の判定文字列**へ差し替え
#         （SIO 版は __wrap_sdspi_* を要求するが、本構成は A1_M5_SDSPI=OFF＝SD と分離する）
#  安全側の作法（電源操作なし／by-id のみ／MAC fail-closed／watchdog_reset／
#    Hash of data verified ×3／PIPESTATUS）は **すべて元のまま**。
#
#  以下は元スクリプトの説明（そのまま維持）:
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
APP="${APP:-$REPO/build/m5-psram/xip/app_xip.bin}"
ELF="${ELF:-$REPO/build/m5-psram/xip/fmp_xip.elf}"

#  SIO プローブは cold boot 不要（SoC リセットで SPI 設定は再現する）。NRUN=1 既定。
NRUN="${NRUN:-1}"
#  120 では [SDIDF] 段に届かない（s6c 実測）。既定 300。
CAPTURE_SEC="${CAPTURE_SEC:-300}"
OUTDIR="${OUTDIR:-$REPO/build/psram}"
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

#  PSRAM の計装本体（カーネル起動前 init と、その結果を報告する probe）
for sym in m5_psram_early_init m5_psram_probe m5_log_now m5_log_now_u32; do
    "$NMBIN" "$ELF" | /usr/bin/grep -qE " [Tt] ${sym}\$" \
        || die "PSRAM 計装が ELF に無い: $sym"
done
#  呼出しが本当に software_init_hook から出ているか（リンク後の実物で確かめる）。
#    シンボルが在ることは「呼ばれる」ことを意味しない（--gc-sections が落とし得る）。
"$TC/xtensa-esp32s3-elf-objdump" -d "$ELF" \
    | /usr/bin/grep -A 40 '^[0-9a-f]* <software_init_hook>:' \
    | /usr/bin/grep -q 'call8.*<m5_psram_early_init>' \
    || die "software_init_hook から m5_psram_early_init への call が無い（呼ばれない）"
#  part5c（2026-07-28）: 早期トレース（[PSE]）の --wrap 群が**実体として在るか**。
#    シンボルが在ることは呼ばれることを意味しないので、下で objdump も見る。
for sym in __wrap_syslog_wri_log __wrap___assert_func \
           __wrap_esp_psram_impl_enable __wrap_esp_psram_impl_get_physical_size \
           __wrap_esp_psram_impl_get_available_size \
           __wrap_esp_mmu_map_get_max_consecutive_free_block_size \
           __wrap_esp_mmu_map_reserve_block_with_caps __wrap_mmu_hal_map_region; do
    "$NMBIN" "$ELF" | /usr/bin/grep -qE " T ${sym}\$" \
        || die "早期トレースの --wrap 実体が ELF に無い: $sym"
done
#  --wrap が **esp_psram_init の中で実際に効いているか**（差し替わっていなければ
#    計装は静かに死ぬ。--gc-sections も含めてここが唯一の実証）。
PSINIT_DIS="$("$TC/xtensa-esp32s3-elf-objdump" -d "$ELF" \
    | /usr/bin/sed -n '/^[0-9a-f]* <esp_psram_init>:/,/^$/p')"
for w in __wrap_syslog_wri_log __wrap_esp_psram_impl_get_available_size \
         __wrap_esp_mmu_map_get_max_consecutive_free_block_size \
         __wrap_mmu_hal_map_region __wrap___assert_func; do
    echo "$PSINIT_DIS" | /usr/bin/grep -q "<${w}>" \
        || die "esp_psram_init の中で $w へ差し替わっていない（--wrap が効いていない）"
done
#  ラッパ自身が __real_ を呼べていること（素通し経路が壊れていないことの実証）。
"$NMBIN" "$ELF" | /usr/bin/grep -qE " T syslog_wri_log\$" \
    || die "__real_syslog_wri_log の実体（syslog_wri_log）が ELF に無い"
#  part5d（2026-07-28）: mmu_hal が **IRAM に居ること**を焼く前に確かめる。
#    ESP-IDF は `components/hal/linker.lf:5` で `mmu_hal (noflash)` を無条件に要求するが、
#    part5c まで本ビルドは flash(0x420xxxxx) に置いていた。ld で IRAM へ移したのが
#    **この ELF で効いているか**は、シンボルの番地でしか分からない
#    （「ld を直した」は「効いている」ではない——part5c で同じ型の罠を踏んだ）。
#    S3: IRAM = 0x4037xxxx-0x403Fxxxx ／ flash IROM XIP = 0x420xxxxx。
for sym in mmu_hal_map_region mmu_hal_check_valid_ext_vaddr_region; do
    _a="$("$NMBIN" "$ELF" | /usr/bin/grep -E " T ${sym}\$" | /usr/bin/awk '{print $1}')"
    [ -n "$_a" ] || die "part5d: $sym が ELF に無い"
    case "$_a" in
        4037*|4038*|4039*|403a*|403b*|403c*|403d*|403e*|403f*) : ;;
        *) die "part5d: $sym が IRAM に居ない（addr=0x$_a）。ld の IRAM 移植が効いていない" ;;
    esac
    say "  part5d: $sym @ 0x$_a （IRAM）"
done
#  negative control（この検査が always-pass でないことの実演）: part5c の ELF は落ちる。
#    build/m5-psram-c が在れば、そこに対して同じ判定を掛けて **NG になること**を見せる。
if [ -f "$REPO/build/m5-psram-c/xip/fmp_xip.elf" ]; then
    _a5c="$("$NMBIN" "$REPO/build/m5-psram-c/xip/fmp_xip.elf" \
            | /usr/bin/grep -E " T mmu_hal_map_region\$" | /usr/bin/awk '{print $1}')"
    case "$_a5c" in
        4037*|4038*|4039*|403a*|403b*|403c*|403d*|403e*|403f*)
            die "part5d の NC が破れている（part5c の ELF まで IRAM 判定を通ってしまう）" ;;
        *) say "  part5d NC: part5c の ELF は mmu_hal_map_region @ 0x$_a5c （flash）＝検査は効いている" ;;
    esac
fi
_mk=0
while IFS= read -r s; do
    [ -n "$s" ] || continue
    /usr/bin/grep -aqF "$s" "$ELF" || die "採取マーカ文字列が ELF に無い: $s"
    _mk=$((_mk+1))
done <<'MARKERS'
[PSE] stage=
[PSE] prev_magic_ng(0=
enter m5_psram_early_init
call esp_mmu_map_init
esp_mmu_map_init returned
call esp_psram_init
esp_psram_init returned (a0=rc)
leave m5_psram_early_init (kernel boot continues)
esp_psram_impl_enable ENTER
esp_psram_impl_enable RETURN
impl_get_physical_size ENTER
impl_get_available_size ENTER
mmu_map_max_free ENTER
mmu_map_reserve ENTER
mmu_hal_map_region ENTER (a0=vaddr a1=len)
reserve our flash window (part5c fix)
mmu_hal_map_region BLOCKED
[PSE] 配置: __real_mmu_hal_map_region=
[PSE] 配置: mmu_hal_check_valid_ext_vaddr_region=
mmu_hal_check_valid (ours) ENTER
mmu_hal_check_valid (ours) RETURN (a0=valid)
about to call __real_mmu_hal_map_region
VERDICT psehaliram=PASS_HAL_IN_IRAM
VERDICT psehaliram=FAIL_HAL_IN_FLASH
==== [PSE] END ====
VERDICT pseprev=VALID
VERDICT pseprev=NO_RECORD
VERDICT psereserve=PASS_HEAD_RESERVED
VERDICT psereserve=FAIL_NOT_AT_HEAD
VERDICT psemap=PASS_NO_OVERLAP
VERDICT psemap=FAIL_WOULD_CLOBBER_FLASH
VERDICT psedeath=ASSERT_TOPPERS
VERDICT psedeath=SYSLOG_NONASSERT
VERDICT psedeath=ASSERT_NEWLIB
VERDICT psearly=PASS_END_REACHED
VERDICT psearly=FAIL_STAGE_MISMATCH
VERDICT psearly=INCONCLUSIVE_NO_RECORD
VERDICT psraminit=PASS_SIZE_8MB_PREINIT
VERDICT psraminit=PASS_SIZE_OTHER_PREINIT
VERDICT psraminit=FAIL_SIZE_ZERO
VERDICT psraminit=FAIL_INIT
VERDICT psraminit=FAIL_PREINIT_NOT_CALLED
VERDICT psraminit=FAIL_STATE_LOST
VERDICT psramrw=PASS_ADDR_PATTERN_WHOLE_RANGE
VERDICT psramrw=FAIL_ADDR_PATTERN
VERDICT psramrw=INCONCLUSIVE_NO_INIT
VERDICT psramrw=INCONCLUSIVE_NO_SIZE
board=PASS_CORES3
camstride_cb=PASS_MIN_AT_640
==== [M5U] M5Unified smoke done ====
MARKERS
#  positive control: 存在しないはずの文字列が 0 であることを実演する。
#    これが無いと「全部在りました」は grep が壊れていても得られる。
if /usr/bin/grep -aqF 'NO_SUCH_MARKER_POSITIVE_CONTROL_XYZ' "$ELF"; then
    die "positive control が破れている（存在しないはずのマーカが ELF に在る）＝検査が信用できない"
fi
say "  PSRAM 計装（early_init の call ＋ --wrap 8 本 ＋ 判定文字列 ${_mk} 本）が ELF に実在／PC も成立"

#  健全性（s6c と同じ）: 音 off / USJ なし / 未定義 0 / __real_ 未解決 0
_i2s="$("$NMBIN" "$ELF" | /usr/bin/grep -c i2s_channel)"
[ "$_i2s" = "0" ] || die "音が off でない（i2s_channel が $_i2s 本）"
_usj="$("$NMBIN" "$ELF" | /usr/bin/grep -c usbjtag)"
[ "$_usj" = "0" ] || die "USJ 経路がリンクされている（A1_CONSOLE_USJ=OFF で焼き直す）"
_real="$("$NMBIN" "$ELF" | /usr/bin/grep -c ' U __real_')"
[ "$_real" = "0" ] || die "未解決の __real_ が $_real 本（--wrap 名の不一致）"
_un="$("$NMBIN" -u "$ELF" | wc -l)"
[ "$_un" = "0" ] || die "未定義参照が $_un 本ある"
say "計装の実在検査: OK（early_init call 1 / --wrap 8 / PSRAM マーカ ${_mk} / PC 0 / 音 off / USJ 0 / __real_ 0 / 未定義 0）"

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
    printf "      [PSE] 早期トレース（これが 0 行なら観測経路がまだ届いていない）:\n"
    /usr/bin/grep -aF '[PSE]' "$OUT" | sed 's/^/        /' | head -80
    printf "      [PSRAM] 行       :\n"
    /usr/bin/grep -aF '[PSRAM]' "$OUT" | sed 's/^/        /' | head -40
    printf "      VERDICT（全キー）:\n"
    /usr/bin/grep -aoE 'VERDICT [a-z_0-9]+=[A-Z_0-9]+' "$OUT" | sort -u | sed 's/^/        /'
done
say "[PSE] stage=… の**最後の行**が死点である（段番号の意味は part5c-ac.md §4 の表が正）。"
say "[PSE] prev_magic_ng=0 なら前回起動のパン屑が残っていた＝prev_stage が前回の死点。"
say "  prev_magic_ng=1 は「初回」と「リセットで SRAM が消えた」の両方を含む＝それだけでは決まらない。"
say "[PSE] が 1 行も無いのに [BOOT] が出るなら、経路張り(m5_pse_route_portc)より前で死んでいる。"
say "psedeath=ASSERT_TOPPERS が出たら、その直後の file/line/exp が死因そのもの（while(1) へ落ちる）。"
