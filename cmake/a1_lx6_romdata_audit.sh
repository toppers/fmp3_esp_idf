#!/usr/bin/env bash
#
#  無印ESP32(LX6)：ROM 予約 DRAM とアプリ .bss/.data の重なりが
#  **実害になる組合せ**をリンク後の ELF で毎回検査する（2026-08-14・A-2）。
#
#  ------------------------------------------------------------------
#  何を検査するか（2 つの条件の積であることが肝）
#  ------------------------------------------------------------------
#  LX6 の flash-XIP リンカは DRAM を 0x3FFB0000〜0x3FFF8000 で切り、ESP-IDF が
#  「ROM 予約」とする SRAM1（0x3FFE0000〜）をアプリへ配る。重なっているだけでは
#  実害にならない。実害になるのは
#      (a) その ROM DRAM の語を読み書きする ROM コードが、この ELF から
#          実際に参照されている（＝呼ばれ得る）
#   かつ
#      (b) その語が、この ELF の .data/.bss/.kernel_bss に**実際に載っている**
#  の両方が成り立つときだけである。本監査は (a) と (b) を独立に測って積を取る。
#
#  (a) の表は cmake/a1_lx6_romdata.conf（cmake/a1_lx6_romdata_gen.py が
#      ROM ELF の逆アセンブルから機械生成。生成方法と未判定の範囲は
#      そのファイル冒頭を読むこと）。
#  (b) は検査対象 ELF のセクションヘッダから毎回実測する。だから構成ごとに
#      答えが変わる（例：BT Classic 構成は ld が BT ROM 域を予約するので
#      BT ROM 関数群は (b) を満たさない＝素通りする）。
#
#  ------------------------------------------------------------------
#  fail-closed
#  ------------------------------------------------------------------
#  引数不足・道具が無い・conf が読めない・ELF が読めない場合は**通さない**。
#  「検査が走らなかった」を「検査が通った」と読み替えない（教訓46）。
#
#  使い方:
#      bash cmake/a1_lx6_romdata_audit.sh <nm> <elf> <conf> <chip>
#  chip が esp32 以外なら SKIP（S3 は DRAM が別配置で ROM 予約域と重ならない）。
#
set -u

if [ $# -ne 4 ]; then
	echo "a1_lx6_romdata_audit: 引数は <nm> <elf> <conf> <chip> の 4 つ（受領=$#）" >&2
	exit 1
fi
NM="$1"; ELF="$2"; CONF="$3"; CHIP="$4"

if [ "${CHIP}" != "esp32" ]; then
	echo "ROMデータ重なり監査: SKIP（chip=${CHIP}。LX6(esp32) 専用）"
	exit 0
fi

for f in "${ELF}" "${CONF}"; do
	if [ ! -r "${f}" ]; then
		echo "a1_lx6_romdata_audit: 読めない: ${f}" >&2
		exit 1
	fi
done
if [ ! -x "${NM}" ]; then
	echo "a1_lx6_romdata_audit: nm が実行できない: ${NM}" >&2
	exit 1
fi
READELF="${NM%nm}readelf"
if [ ! -x "${READELF}" ]; then
	echo "a1_lx6_romdata_audit: readelf が実行できない: ${READELF}" >&2
	exit 1
fi

PY=$(command -v python3) || {
	echo "a1_lx6_romdata_audit: python3 が無い" >&2; exit 1; }

"${NM}" "${ELF}" > "${ELF}.romdata_nm.txt" 2>/dev/null
nm_rc=$?
if [ ${nm_rc} -ne 0 ]; then
	echo "a1_lx6_romdata_audit: nm が失敗（rc=${nm_rc}）: ${ELF}" >&2
	exit 1
fi
"${READELF}" -SW "${ELF}" > "${ELF}.romdata_sec.txt" 2>/dev/null
re_rc=$?
if [ ${re_rc} -ne 0 ]; then
	echo "a1_lx6_romdata_audit: readelf が失敗（rc=${re_rc}）: ${ELF}" >&2
	exit 1
fi

"${PY}" - "${CONF}" "${ELF}.romdata_nm.txt" "${ELF}.romdata_sec.txt" <<'PYEOF'
import re, sys

conf_path, nm_path, sec_path = sys.argv[1], sys.argv[2], sys.argv[3]

#  ---- (a) ROM 側の表 ----
danger = {}     # addr -> (name, [words], unknown)
allow = set()
try:
    for line in open(conf_path, encoding='utf-8'):
        line = line.rstrip('\n')
        if not line or line.startswith('#'):
            continue
        f = line.split('|')
        if f[0] == 'ROMFN' and len(f) >= 5:
            danger[int(f[1], 16)] = (f[2],
                                     [int(w, 16) for w in f[3].split(',') if w],
                                     f[4].strip())
        elif f[0] == 'ALLOW' and len(f) >= 2:
            allow.add(f[1])
except OSError as e:
    print('a1_lx6_romdata_audit: conf 読み込み失敗: %s' % e, file=sys.stderr)
    sys.exit(1)
if not danger:
    print('a1_lx6_romdata_audit: conf に ROMFN が 1 行も無い（表が壊れている）',
          file=sys.stderr)
    sys.exit(1)

#  ---- (b) この ELF が実際に占める DRAM ----
occupied = []
for line in open(sec_path, encoding='utf-8', errors='replace'):
    m = re.search(r'\]\s+(\S+)\s+(PROGBITS|NOBITS)\s+([0-9a-f]{8})\s+[0-9a-f]+\s+([0-9a-f]+)\s',
                  line)
    if not m:
        continue
    name, addr, size = m.group(1), int(m.group(3), 16), int(m.group(4), 16)
    if size == 0:
        continue
    #  DRAM に置かれる書込み可能セクションだけを見る（.rodata 等は対象外）。
    if 0x3FF80000 <= addr < 0x40000000:
        occupied.append((addr, addr + size, name))
occupied.sort()
if not occupied:
    print('a1_lx6_romdata_audit: DRAM セクションが 1 つも見つからない（判定不能）',
          file=sys.stderr)
    sys.exit(1)


def owner(word):
    for lo, hi, name in occupied:
        if lo <= word < hi:
            return name
    return None


#  ---- ELF が参照している ROM コード番地 ----
refd = {}
for line in open(nm_path, encoding='utf-8', errors='replace'):
    p = line.split()
    if len(p) != 3 or len(p[0]) != 8:
        continue
    try:
        a = int(p[0], 16)
    except ValueError:
        continue
    if 0x40000000 <= a < 0x40070000:
        refd.setdefault(a, set()).add(p[2])

hits, allowed, unknown_n = [], [], 0
for a, syms in sorted(refd.items()):
    if a not in danger:
        continue
    name, words, unk = danger[a]
    live = [(w, owner(w)) for w in words]
    live = [(w, o) for w, o in live if o is not None]
    if not live:
        continue                     # (b) 不成立＝この構成では重ならない
    if unk:
        unknown_n += 1
    if (syms & allow) or (name in allow):
        allowed.append((a, name, live))
    else:
        hits.append((a, name, sorted(syms), live))

if hits:
    print('ROMデータ重なり監査: FAIL — 重なり域の ROM データを触る ROM 関数が'
          ' %d 件リンクされている' % len(hits), file=sys.stderr)
    for a, name, syms, live in hits:
        print('   0x%08x %s  参照名=%s' % (a, name, ','.join(syms)), file=sys.stderr)
        for w, o in live:
            print('        語 0x%08x が %s に載っている' % (w, o), file=sys.stderr)
    print('   → ROM 依存を外す（強シンボル置換等）か、cmake/a1_lx6_romdata.conf の'
          ' ALLOW へ根拠つきで足すこと。', file=sys.stderr)
    print('   前例: 非公開作業記録/20260813-lx6-i2c-hang/（ets_delay_us）・'
          '非公開作業記録/20260814-lx6-rom-deps/', file=sys.stderr)
    sys.exit(1)

print('ROMデータ重なり監査: OK（ROM 関数 %d 個の表を検査 / 参照 ROM 番地 %d 個 / '
      '重なり実害 0 件 / 受容 %d 件%s）'
      % (len(danger), len(refd), len(allowed),
         ('・うち callx で未判定を含む %d 件' % unknown_n) if unknown_n else ''))
PYEOF
rc=$?
rm -f "${ELF}.romdata_nm.txt" "${ELF}.romdata_sec.txt"
exit ${rc}
