#!/usr/bin/env python3
#
#  無印ESP32(LX6) の「ROM コードが読み書きする ROM DRAM が、アプリの DRAM と
#  重なっている」危険の**全数表**を機械生成する（2026-08-14・A-2）。
#
#  ------------------------------------------------------------------
#  なぜ要るか
#  ------------------------------------------------------------------
#  LX6 の flash-XIP リンカは DRAM を 0x3FFB0000〜0x3FFF8000 で切っており、
#  ESP-IDF が「ROM 予約」とする SRAM1（0x3FFE0000〜）をアプリの .bss へ配る。
#  その中に ROM の可変データが在る。2026-08-13（e3ce805）に
#  `g_ticks_per_us`（0x3ffe01e0）がアプリ変数に踏まれて `ets_delay_us` が
#  壊れる欠陥が実機で確認された。あのときの直しは「その 1 語への依存を外す」
#  ものであり、**重なりそのものは残っている**。
#
#  そこで「重なり域の ROM データを読む ROM 関数」を ROM ELF から全数抽出し、
#  リンク後の ELF がそのどれかを参照していないかを毎ビルド検査できる形
#  （cmake/a1_lx6_romdata.conf ＋ cmake/a1_lx6_romdata_audit.sh）にする。
#
#  ------------------------------------------------------------------
#  判定の作り方（何を根拠にしているか・どこが未判定か）
#  ------------------------------------------------------------------
#  (1) ROM ELF（~/.espressif/tools/esp-rom-elfs/<ver>/esp32_rev0_rom.elf）を
#      逆アセンブルし、各 ROM 関数の `l32r` が作る定数のうち
#      DRAM 域（既定 0x3FFB0000..0x3FFF8000）に落ちるものを集める。
#      Xtensa は 32bit 即値を movi で作れない（12bit 符号付きまで）ので、
#      DRAM の絶対番地は必ず l32r のリテラルとして現れる。
#  (2) 直接呼び（call0/call4/call8/call12/j）の閉包を取る。
#  (3) **間接呼び（callx*）は直接は追えない**。ただし実運用で唯一意味を持つ
#      間接表 `rom_phyFuns`（0x3ffae0c0、108 エントリ。libphy.a が
#      `phy_get_romfuncs()` で受け取り callx で呼ぶ）は、表の中身を ROM ELF の
#      .data_phyrom から読み出して `phy_get_romfuncs -> 各エントリ` という
#      辺として明示的に足す。これで PHY 校正経路が ROM の `ets_delay_us`
#      （= g_ticks_per_us を読む）へ届くことが表に出る。
#      それ以外の callx は追えないので、閉包に callx を含む関数には
#      `?callx` 印を付けて**未判定であることを明示**する（黙って安全側と
#      言わない）。
#
#  使い方:
#      python3 cmake/a1_lx6_romdata_gen.py \
#          [--rom-elf <path>] [--objdump <path>] > cmake/a1_lx6_romdata.conf
#
import argparse
import bisect
import os
import re
import struct
import subprocess
import sys

DRAM_LO = 0x3FFB0000
DRAM_HI = 0x3FFF8000

HDR = re.compile(r'^([0-9a-f]{8}) <(.+)>:$')
L32 = re.compile(r'^\s*[0-9a-f]{8}:\s+\S+\s+l32r\s+a\d+,\s*[0-9a-f]+ <[^>]*> \(([0-9a-f]+) ')
CALL = re.compile(r'^\s*[0-9a-f]{8}:\s+\S+\s+(?:call0|call4|call8|call12|j)\s+'
                  r'([0-9a-f]+) <([^>+]+)(?:\+0x[0-9a-f]+)?>')
CALLX = re.compile(r'^\s*[0-9a-f]{8}:\s+\S+\s+callx\d')


def rom_dram_objects():
    """ROM の DRAM オブジェクト（番地→名前）。表示用の帰属解決に使う。"""
    return [
        (0x3FFB8000, 0x7F70, '.bss_btdm (BT controller ROM bss)'),
        (0x3FFE0000, 0x0010, 'ROM from_now_on marker'),
        (0x3FFE0010, 0x0040, 'gpio_* (PRO)'),
        (0x3FFE0050, 0x0190, 'uart_* (PRO): gTxMsg/RecvBuff/UartDev'),
        (0x3FFE01E0, 0x0010, 'g_ticks_per_us (PRO)'),
        (0x3FFE01F0, 0x0250, 'ets_* (PRO): ets_readySet_/l_taskCB/timer_list 他'),
        (0x3FFE0440, 0x0420, '_xtos_* data (PRO): exc/c/interrupt handler tables'),
        (0x3FFE0860, 0x0AC0, '_xtos_* bss (PRO): Pri_4/Pri_5 stacks'),
        (0x3FFE1320, 0x2C00, '.stack_pro (ROM stack)'),
        (0x3FFE3F20, 0x0040, 'gpio_* (APP)'),
        (0x3FFE3F60, 0x0190, 'uart_* (APP)'),
        (0x3FFE40F0, 0x0010, 'g_ticks_per_us_app (APP)'),
        (0x3FFE4100, 0x0250, 'ets_* (APP)'),
        (0x3FFE4350, 0x0420, '_xtos_* data (APP)'),
        (0x3FFE4770, 0x0AC0, '_xtos_* bss (APP)'),
        (0x3FFE5230, 0x2C00, '.stack_app (ROM APP stack)'),
    ]


def owner_of(addr):
    for start, size, name in rom_dram_objects():
        if start <= addr < start + size:
            return name
    return '(未同定 ROM DRAM)'


def load_graph(dis_text):
    lits, calls, callx, starts = {}, {}, set(), []
    cur = None
    for line in dis_text.splitlines():
        m = HDR.match(line)
        if m:
            cur = m.group(2)
            lits.setdefault(cur, set())
            calls.setdefault(cur, set())
            starts.append((int(m.group(1), 16), cur))
            continue
        if cur is None:
            continue
        m = L32.match(line)
        if m:
            v = int(m.group(1), 16)
            if DRAM_LO <= v < DRAM_HI:
                lits[cur].add(v)
            continue
        if CALLX.match(line):
            callx.add(cur)
            continue
        m = CALL.match(line)
        if m and m.group(2) != cur:
            calls[cur].add(m.group(2))
    starts.sort()
    return lits, calls, callx, starts


def phyfuns_edges(rom_elf, byaddr):
    """rom_phyFuns（0x3ffae0c0・.data_phyrom）の中身を読み、間接辺を作る。"""
    out = subprocess.run(['readelf', '-SW', rom_elf],
                         capture_output=True, text=True).stdout
    off = size = None
    for line in out.splitlines():
        m = re.search(r'\.data_phyrom\s+PROGBITS\s+([0-9a-f]{8})\s+([0-9a-f]+)\s+([0-9a-f]+)',
                      line)
        if m:
            off, size = int(m.group(2), 16), int(m.group(3), 16)
            break
    if off is None:
        return []
    with open(rom_elf, 'rb') as fh:
        fh.seek(off)
        blob = fh.read(size)
    names = []
    for i in range(0, len(blob) - 3, 4):
        p = struct.unpack('<I', blob[i:i + 4])[0]
        n = byaddr.get(p)
        if n is not None:
            names.append(n)
    return sorted(set(names))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom-elf',
                    default=os.path.expanduser(
                        '~/.espressif/tools/esp-rom-elfs/20241011/esp32_rev0_rom.elf'))
    ap.add_argument('--objdump', default='xtensa-esp32-elf-objdump')
    args = ap.parse_args()

    if not os.path.exists(args.rom_elf):
        sys.exit('a1_lx6_romdata_gen: ROM ELF が無い: %s' % args.rom_elf)
    dis = subprocess.run([args.objdump, '-d', args.rom_elf],
                         capture_output=True, text=True).stdout
    if not dis:
        sys.exit('a1_lx6_romdata_gen: 逆アセンブルが空（objdump=%s）' % args.objdump)

    lits, calls, callx, starts = load_graph(dis)
    byaddr = {a: n for a, n in starts}

    #  間接表 rom_phyFuns の辺を足す（本ファイル冒頭 (3) 参照）。
    #  表を引く ROM 側の入口は 3 つ（いずれも `l32r 0x3ffae0c0` + `callx8` を実測）:
    #    phy_get_romfuncs      表そのものを返す（libphy.a が受け取って callx で呼ぶ）
    #    rom_i2c_writeReg      表の +156 の 1 エントリだけを呼ぶ
    #    rom_i2c_writeReg_Mask 同上
    #  後 2 者は表全体ではなく 1 エントリだが、**安全側に表全体**を辺として足す
    #  （どのエントリかを固定値として焼くと、ROM 版が変わったとき静かに間違える）。
    phy = phyfuns_edges(args.rom_elf, byaddr)
    if phy:
        for entry in ('phy_get_romfuncs', 'rom_i2c_writeReg', 'rom_i2c_writeReg_Mask'):
            calls.setdefault(entry, set()).update(phy)

    sys.setrecursionlimit(50000)
    memo = {}

    def reach(fn, stack=frozenset()):
        if fn in memo:
            return memo[fn]
        if fn in stack:
            return set(), False
        words = set(lits.get(fn, ()))
        unknown = fn in callx
        for callee in calls.get(fn, ()):
            w, u = reach(callee, stack | {fn})
            words |= w
            unknown = unknown or u
        if not stack:
            memo[fn] = (words, unknown)
        return words, unknown

    rows = []
    for addr, name in starts:
        words, unknown = reach(name)
        if words:
            rows.append((addr, name, sorted(words), unknown))
    rows.sort()

    print('#  自動生成（cmake/a1_lx6_romdata_gen.py）。手で編集しないこと。')
    print('#  ROM ELF : %s' % args.rom_elf)
    print('#  DRAM 域 : 0x%08X..0x%08X（LX6 flash-XIP の DRAM。'
          'この範囲の ROM データはアプリ .bss と重なり得る）' % (DRAM_LO, DRAM_HI))
    print('#')
    print('#  書式:  ROMFN|<16進番地>|<名前>|<触る ROM DRAM 語（16進, カンマ区切り）>|'
          '<callxで未判定なら ?callx>')
    print('#         ALLOW|<名前>|<受容の根拠>')
    print('#  ALLOW に無い ROMFN の番地がリンク後 ELF のシンボルに在れば FAIL。')
    print('#')
    print('#  総数: ROM 関数 %d 個中 %d 個が DRAM 域の ROM データへ届く。' %
          (len(starts), len(rows)))
    print('#')
    for addr, name, words, unknown in rows:
        print('ROMFN|%08x|%s|%s|%s' %
              (addr, name, ','.join('%08x' % w for w in words),
               '?callx' if unknown else ''))
    print('#')
    print('#  ---- 受容（allowlist）----')
    print('#  ets_update_cpu_frequency は本ポートが**意図して**呼ぶ唯一の ROM 関数で、')
    print('#  g_ticks_per_us(0x3ffe01e0) を書く。これは ROM の PHY 校正ルーチン')
    print('#  （rom_phyFuns 経由・libphy.a が callx で呼ぶ）が ROM 版 ets_delay_us')
    print('#  を通して読む語なので、正しい値を入れておく必要がある。')
    print('#  同じ語がアプリ .bss とも重なっている（構造的な残件）。')
    print('#  詳細と危険度: 非公開作業記録/20260814-lx6-rom-deps/README.md')
    print('ALLOW|ets_update_cpu_frequency|'
          'target_kernel_impl.c が CPU 昇圧時に 2 回呼ぶ。g_ticks_per_us を正しい値へ。')
    print('ALLOW|ets_update_cpu_frequency_rom|同上（本ポートが付けた別名）。')
    print('ALLOW|phy_get_romfuncs|'
          'libphy.a が ROM PHY 表(rom_phyFuns)を受け取る入口。表の 10 エントリが'
          ' ROM 版 ets_delay_us を通して g_ticks_per_us を読むため、その値が'
          '正しいことに依存する（上の ets_update_cpu_frequency が担保）。')
    print('ALLOW|rom_i2c_writeReg|同じ表の 1 エントリを呼ぶ（安全側に表全体を辺として'
          '数えている）。依存の実体は phy_get_romfuncs と同じ。')
    print('ALLOW|rom_i2c_writeReg_Mask|同上。')


if __name__ == '__main__':
    main()
