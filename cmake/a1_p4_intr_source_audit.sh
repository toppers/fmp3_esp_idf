#!/bin/bash
#
#  ESP32-P4: 本 repo が直値で持っている「割込みソース番号」が、pin した ESP-IDF の
#  enum と一致していることの機械照合
#  ==========================================================================
#  C-1（2026-08-15）。判定基準: 非公開作業記録/20260815-p4-clic-intr-shim/AC.md D-4d
#
#  なぜ要るか:
#    seam は ESP-IDF を 1 本もリンクしないので、`ETS_*_INTR_SOURCE` を
#    **直値で持つしかない**（`esp32p4.h` の `USB_SERIAL_JTAG_INTR_SOURCE 22`、
#    `esp/eth/os/fmp3_eth_pools.h` の EMAC=92、本シムの probe の `SRC_*` が既にそう）。
#    直値は**腐る**——ESP-IDF の版を上げて `interrupts.h` の enum に 1 行入れば、
#    それ以降のソース番号が全部ずれる。しかも
#      「割込みマトリクスの別のソースへ配線される」
#      ＝**リンクは通り、ビルドも通り、実機で割込みが来ないだけ**
#    という、最も見つけにくい形で壊れる。
#    ⇒ 直値を書いた側と、pin した esp-idf の enum を、configure のたびに突き合わせる。
#
#  何を見るか（すべて**現物から抽出**する。表を手で写さない）:
#    - esp-idf 側 … esp-idf/components/soc/esp32p4/include/soc/interrupts.h の
#                    enum を評価する（`= <数>` と `= <他の要素名>` を解釈する）
#    - repo 側   … esp/shim/app/clicintr_probe/clicintr_probe.c の
#                    `#define SRC_<NAME> <数>` （NAME は ETS_<NAME>_SOURCE に対応）
#                  fmp3/arch/riscv_gcc/esp32p4/esp32p4.h の
#                    `#define USB_SERIAL_JTAG_INTR_SOURCE <数>`
#
#  【この検査自身の裏取り】enum 評価器が正しいことは、**repo 側の独立な 2 つの
#  実績値**を再現できることで示す:
#    - `USB_SERIAL_JTAG_INTR_SOURCE = 22`（`esp32p4.h`。実機でコンソール割込みが動く）
#    - `ETH_MAC = 92`（`esp/eth/os/fmp3_eth_pools.h`。段E で実機 Ethernet が動いた）
#  どちらかが再現できなければ、**評価器が壊れている**として rc=2 で止まる
#  （「照合が全部一致した」は、比較器が壊れていても得られる）。
#
#  使い方:
#    bash cmake/a1_p4_intr_source_audit.sh
#  終了コード: 0=一致 / 1=不一致 / 2=検査できない（抽出・評価に失敗）
#
set -u
HERE="$(cd "$(dirname "$0")" && pwd -P)"
REPO="$(cd "$HERE/.." && pwd -P)"

IDF_INTR="$REPO/esp-idf/components/soc/esp32p4/include/soc/interrupts.h"
PROBE="$REPO/esp/shim/app/clicintr_probe/clicintr_probe.c"
CHIP="$REPO/fmp3/arch/riscv_gcc/esp32p4/esp32p4.h"
#  段T8（2026-08-18）: タッチのイベント駆動化が `SRC_GPIO_INTR0 74` を直値で持つ。
#  **直値を持つ場所が増えたら必ずここへ足すこと**——足さないと、その 1 本だけ
#  検査から外れる（「検査は通ったが、検査していないものが壊れていた」形）。
TOUCH_IRQ="$REPO/esp/p4touch/p4touch_irq.h"

say() { echo "[p4-intr-source-audit] $*"; }
bad() { say "$*" >&2; }

for f in "$IDF_INTR" "$PROBE" "$CHIP" "$TOUCH_IRQ"; do
    [ -f "$f" ] || { bad "検査できない: ファイルが無い: $f（esp-idf submodule 未取得？）"; exit 2; }
done

PY="$(command -v python3)" || { bad "検査できない: python3 が無い"; exit 2; }

"$PY" - "$IDF_INTR" "$PROBE" "$CHIP" "$TOUCH_IRQ" <<'PYEOF'
import re, sys

idf_path, probe_path, chip_path, touchirq_path = (
    sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4])

def die(msg, rc=2):
    print("[p4-intr-source-audit] " + msg, file=sys.stderr)
    sys.exit(rc)

#  ---- esp-idf の enum を評価する ----
src = open(idf_path).read()
src = re.sub(r'/\*.*?\*/', '', src, flags=re.S)
try:
    head = src.index('typedef enum')
    body = src[src.index('{', head):]
    body = body[:body.index('}')]
except ValueError:
    die("検査できない: interrupts.h から enum 本体を切り出せなかった")

vals, val = {}, 0
for line in body.splitlines():
    line = re.sub(r'//.*', '', line).strip().rstrip(',').strip()
    if not line or line == '{':
        continue
    m = re.match(r'^(ETS_\w+)\s*(?:=\s*(.+))?$', line)
    if not m:
        continue
    name, expr = m.group(1), m.group(2)
    if expr is not None:
        e = expr.strip().rstrip(',').strip()
        if e in vals:
            val = vals[e]
        else:
            try:
                val = int(e, 0)
            except ValueError:
                die("検査できない: enum の初期化子を評価できない: %s = %s" % (name, e))
    vals[name] = val
    val += 1

if len(vals) < 50:
    die("検査できない: enum の要素が %d 個しか取れなかった（切り出しに失敗した疑い）" % len(vals))

#  ---- 評価器そのものの裏取り（positive control 相当）----
#  repo 側の独立な実績値 2 つを再現できること。できなければ検査を信用しない。
def need(name, want, why):
    got = vals.get(name)
    if got != want:
        die("検査できない: 評価器の裏取りに失敗（%s は %s のはず[%s]だが %s と評価された）"
            % (name, want, why, got))

need('ETS_USB_SERIAL_JTAG_INTR_SOURCE', 22,
     'esp32p4.h の USB_SERIAL_JTAG_INTR_SOURCE。実機でコンソール割込みが動いている')
need('ETS_ETH_MAC_INTR_SOURCE', 92,
     'esp/eth/os/fmp3_eth_pools.h。段E で実機 Ethernet が動いた')

#  ---- repo 側の直値を集める ----
checks = []   # (表示名, enum名, 値, 出典)

pr = open(probe_path).read()
found = re.findall(r'^#define\s+SRC_([A-Z0-9_]+)\s+(\d+)\s*$', pr, flags=re.M)
if not found:
    die("検査できない: probe から SRC_* を 1 つも抽出できなかった")
for nm, v in found:
    checks.append(("SRC_" + nm, "ETS_" + nm + "_SOURCE", int(v), "clicintr_probe.c"))

ch = open(chip_path).read()
m = re.search(r'^#define\s+USB_SERIAL_JTAG_INTR_SOURCE\s+\D*(\d+)', ch, flags=re.M)
if not m:
    die("検査できない: esp32p4.h から USB_SERIAL_JTAG_INTR_SOURCE を抽出できなかった")
checks.append(("USB_SERIAL_JTAG_INTR_SOURCE", "ETS_USB_SERIAL_JTAG_INTR_SOURCE",
               int(m.group(1)), "esp32p4.h"))

#  段T8: タッチのイベント駆動化（`esp/p4touch/p4touch_irq.h` の SRC_GPIO_INTR0）。
#  probe と同じ書式（`#define SRC_<NAME> <数>` -> `ETS_<NAME>_SOURCE`）で読む。
ti = open(touchirq_path).read()
found_ti = re.findall(r'^#define\s+SRC_([A-Z0-9_]+)\s+(\d+)\s*$', ti, flags=re.M)
if not found_ti:
    die("検査できない: p4touch_irq.h から SRC_* を 1 つも抽出できなかった"
        "（書式を変えたなら、この検査も一緒に直すこと）")
for nm, v in found_ti:
    checks.append(("SRC_" + nm, "ETS_" + nm + "_SOURCE", int(v), "p4touch_irq.h"))

ng = 0
for disp, ets, v, where in checks:
    if ets not in vals:
        print("[p4-intr-source-audit] NG: %s (%s) が esp-idf の enum に無い" % (disp, ets),
              file=sys.stderr)
        ng += 1
        continue
    if vals[ets] != v:
        print("[p4-intr-source-audit] NG: %s=%d (%s) だが esp-idf の %s は %d"
              % (disp, v, where, ets, vals[ets]), file=sys.stderr)
        ng += 1

if len(checks) < 2:
    die("検査できない: 比較が %d 件しかない" % len(checks))

if ng:
    print("[p4-intr-source-audit] NG: 不一致 %d 件（比較 %d 件）" % (ng, len(checks)),
          file=sys.stderr)
    sys.exit(1)

print("[p4-intr-source-audit] OK: 一致（比較 %d 件 / enum %d 要素）" % (len(checks), len(vals)))
PYEOF
exit $?
