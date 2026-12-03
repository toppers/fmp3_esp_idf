#!/bin/bash
#
#  ESP32-P4 seam: FMP3 の ELF から esp_image（app_xip.bin）を作り、
#  **bootloader が課す条件を満たしているかを焼く前に検査する**（fail-closed）。
#
#  段4（2026-08-14）。正本 非公開作業記録/20260814-p4-integration-plan/PLAN.md §3 段4、
#  判定基準 非公開作業記録/20260814-p4-stage4/AC.md（H-1 の机上側はこの台本が毎回撃つ）。
#
#  使い方:
#     PY=<esptool python> bash cmake/a1_p4_seam_image.sh <fmp.elf> <out.bin>
#
#  検査する条件（すべて esp-idf v5.5.4 の一次資料に対応）:
#    C-1  flash/psram にマップされるセグメントが**ちょうど 2 本**
#         （bootloader_utility.c:836,843 の assert(rom_index<2)/assert(rom_index==2)。
#          この assert は本 repo が建てた P4 bootloader で**生きている**
#          ——sdkconfig の CONFIG_COMPILER_OPTIMIZATION_ASSERTION_LEVEL=2、
#          bootloader の compile_commands.json に -DNDEBUG 0 件、
#          bootloader.elf の strings に "rom_index == 2" が実在。段4 README §1）
#    C-2  segment #0 の先頭 4 バイトが ESP_APP_DESC_MAGIC_WORD (0xABCD5432)
#         （esp_image_format.c:767-777 が segment #0 を esp_app_desc_t として読む）
#    C-3  マップされる各セグメントが (file_offs % 64KB) == (vaddr % 64KB)
#         （esp_image_format.c:873-880）
#    C-4  エントリ番地が、イメージが実際に配るセグメントのどれかに載っていること
#         （text は全部 flash IROM に置く設計。ld 冒頭の「IRAM に置くもの」参照）
#    C-5  RAM セグメントが bootloader の iram_loader_seg（0x4FF2CBD0）に届かないこと
#         （届くと bootloader 自身のロード処理を上書きして死ぬ）
#
#  **常に PASS する検査を作らない**ための注記: 各条件は「本数」「値」を実測から
#  取って比較している。positive control（条件を崩したイメージで実際に落ちること）は
#  段4 README §2-3 に実演を置いた。
#
set -u

ELF="${1:-}"
OUT="${2:-}"
PY="${PY:-}"
CHIP=esp32p4

die() { echo "[p4-seam-image] NG: $*" >&2; exit 1; }

[ -n "$ELF" ] && [ -f "$ELF" ] || die "ELF が無い: $ELF"
[ -n "$OUT" ] || die "出力先が空"
[ -n "$PY" ] && [ -x "$PY" ] || die "esptool 用 python が無い: $PY"

mkdir -p "$(dirname "$OUT")" || die "出力先を作れない"

#  ---- elf2image ----
#  引数は実 ESP-IDF アプリ（tools/fmp_loader）の build.ninja から採った実測値:
#    --flash_mode dio --flash_freq 80m --flash_size 2MB --min-rev-full 100 --max-rev-full 199
#  min/max-rev-full は **必須**——M5Stamp ESP32P4 は rev v1.3(=103) の初期シリコンで、
#  esptool 既定のリビジョン範囲だと bootloader_common_check_chip_validity() に弾かれる。
LOG="$OUT.elf2image.log"
if ! "$PY" -m esptool --chip "$CHIP" elf2image \
        --flash_mode dio --flash_freq 80m --flash_size 2MB \
        --min-rev-full 100 --max-rev-full 199 \
        -o "$OUT" "$ELF" > "$LOG" 2>&1; then
    sed 's/^/    /' "$LOG" >&2
    die "elf2image が失敗した（$LOG）"
fi
[ -f "$OUT" ] || die "elf2image が出力を作らなかった（$LOG）"

#  ---- イメージを直読して検査する（esptool の判定文字列に依存しない）----
"$PY" - "$OUT" <<'PYEOF'
import struct, sys

path = sys.argv[1]
img  = open(path, 'rb').read()

MAGIC        = 0xE9
APPDESC_MAGIC= 0xABCD5432
DROM_LOW, DROM_HIGH   = 0x40000000, 0x44000000   # soc.h:152-155（P4 は D/I 同一窓）
PSRAM_LOW, PSRAM_HIGH = 0x48000000, 0x4C000000   # soc.h:157-158
IRAM_LOW, IRAM_HIGH   = 0x4FF00000, 0x4FFC0000   # soc.h:168-171
LOADER_SEG            = 0x4FF2CBD0               # bootloader.ld の ASSERT 値（実測）
PAGE                  = 0x10000

def ng(msg):
    print("[p4-seam-image] NG: " + msg, file=sys.stderr)
    sys.exit(1)

if img[0] != MAGIC:
    ng("イメージの magic が 0xE9 でない: 0x%02x" % img[0])

magic, segs, spi_mode, spi_size, entry = struct.unpack('<BBBBI', img[:8])
off = 24                                        # 0x18: ヘッダ（拡張ヘッダ込み）

mapped = []      # (index, load_addr, file_offs, length)
ram    = []
pad    = []
seg0_data_off = None
for i in range(segs):
    load, dlen = struct.unpack('<II', img[off:off+8])
    data_off = off + 8
    if i == 0:
        seg0_data_off = data_off
    if (DROM_LOW <= load < DROM_HIGH) or (PSRAM_LOW <= load < PSRAM_HIGH):
        mapped.append((i, load, data_off, dlen))
    elif load < 0x10000000:
        #  esptool が MMU 整合のために差し込む padding セグメント（load=0）。
        #  bootloader も should_load() で load_addr < 0x10000000 を
        #  「非ロードのための予約値」として捨てる（esp_image_format.c:901-910）。
        pad.append((i, load, data_off, dlen))
    else:
        ram.append((i, load, data_off, dlen))
    off = data_off + dlen

print("[p4-seam-image] segments=%d entry=0x%08x mapped=%d ram=%d pad=%d"
      % (segs, entry, len(mapped), len(ram), len(pad)))
for i, load, fo, dlen in mapped:
    print("[p4-seam-image]   mapped seg%d load=0x%08x file_offs=0x%06x len=%d" % (i, load, fo, dlen))
for i, load, fo, dlen in ram:
    print("[p4-seam-image]   ram    seg%d load=0x%08x file_offs=0x%06x len=%d" % (i, load, fo, dlen))
for i, load, fo, dlen in pad:
    print("[p4-seam-image]   pad    seg%d load=0x%08x file_offs=0x%06x len=%d (esptool の整合用・bootloader は捨てる)" % (i, load, fo, dlen))

#  C-1: assert(rom_index == 2)
if len(mapped) != 2:
    ng("flash マップされるセグメントが %d 本（bootloader は assert(rom_index==2) を課す）"
       % len(mapped))

#  C-2: segment #0 の先頭が app_desc
if mapped[0][0] != 0:
    ng("segment #0 が flash マップセグメントでない（app_desc は segment #0 の先頭で読まれる）")
w = struct.unpack('<I', img[seg0_data_off:seg0_data_off+4])[0]
if w != APPDESC_MAGIC:
    ng("segment #0 先頭が app_desc magic でない: 0x%08x（期待 0x%08x）" % (w, APPDESC_MAGIC))

#  C-3: (file_offs % 64KB) == (vaddr % 64KB)
for i, load, fo, dlen in mapped:
    if (fo % PAGE) != (load % PAGE):
        ng("seg%d の MMU 整合が崩れている: file_offs%%64K=0x%x vaddr%%64K=0x%x"
           % (i, fo % PAGE, load % PAGE))

#  C-4: エントリが、実際に配るセグメントのどれかに載っていること
#      （SRAM 常駐でなくてよい。text は全部 flash IROM に置く設計＝ld 冒頭の理由。
#        bootloader は cache を有効化してから entry へ jump する）
covered = False
for i, load, fo, dlen in (mapped + ram):
    if load <= entry < load + dlen:
        covered = True
        break
if not covered:
    ng("entry 0x%08x を含むセグメントがイメージに無い（どのセグメントにも載っていない）" % entry)

#  C-5: RAM セグメントが bootloader の iram_loader_seg に届かない
for i, load, fo, dlen in ram:
    if not (IRAM_LOW <= load < IRAM_HIGH):
        ng("ram seg%d の load 0x%08x が内蔵 SRAM の外" % (i, load))
    end = load + dlen
    if end > LOADER_SEG:
        ng("ram seg%d が 0x%08x まで伸びており bootloader の iram_loader_seg(0x%08x) を侵す"
           % (i, end, LOADER_SEG))

print("[p4-seam-image] OK: C-1〜C-5 すべて満たす（mapped=2 / app_desc / MMU 整合 / entry がセグメント上 / loader 非侵食）")
PYEOF
rc=$?
[ "$rc" -eq 0 ] || exit "$rc"

sha="$(sha256sum "$OUT" | cut -d' ' -f1)"
echo "[p4-seam-image] app_xip.bin sha256=$sha"
exit 0
