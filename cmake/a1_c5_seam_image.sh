#!/bin/bash
#
#  ESP32-C5 seam: FMP3 の ELF から esp_image（app_xip.bin）を作り、
#  **bootloader が課す条件を満たしているかを焼く前に検査する**（fail-closed）。
#
#  計画 3 段2（2026-09-16）。cmake/a1_c6_seam_image.sh（C6 段2-4、C-1..C-8）の写し。
#  正本の計画 非公開作業記録/20260915-c5-plan/PLAN-stage2-impl.md Task 2。
#
#  使い方:
#     PY=<esptool python> PAGE=0x10000 bash cmake/a1_c5_seam_image.sh <fmp.elf> <out.bin>
#  PAGE 省略時は 0x10000（Task 1 で読んだ bootloader の CONFIG_MMU_PAGE_SIZE の
#  実測値）。**決め打ちにしない** -- 実測値が変わったら呼び出し側
#  （cmake/a1_c5_stage1.cmake の A1_C5_MMU_PAGE）だけを直せばよい。
#
#  C6 版から変えた値（すべて esp-idf v5.5.4 の一次資料）:
#    CHIP=esp32c5、DROM/IROM 窓 0x42000000..0x44000000（soc/esp32c5/include/soc/
#    soc.h:148-153、DROM==IROM、32 MiB 固定窓）、内蔵 SRAM 0x40800000..0x40860000
#    （soc.h:158-161、384 KiB）、LOADER_SEG=0x4084E5A0（bootloader/subproject/main/ld/
#    esp32c5/bootloader.ld:48 の ASSERT）、partitions.csv は esp/boot/seam_c5/。
#    C5 は SOC_MMU_PAGE_SIZE_CONFIGURABLE を定義しない（soc_caps.h に無い）ので
#    bootloader は app_desc の mmu_page_size を読まず CONFIG_MMU_PAGE_SIZE=0x10000
#    を無条件に使う（esp_image_format.c:834-862 の #else 枝）。C-3 の PAGE は
#    その値。
#
#  検査する条件（C6 と同じ C-1..C-8 に C-9 を足した。C5 も SOC_MMU_DI_VADDR_SHARED
#  経路 = bootloader_utility.c:804 の #if、soc_caps.h:326）:
#    C-1  flash にマップされるセグメントが**ちょうど 2 本**
#         （bootloader_utility.c:836,843 の assert(rom_index<2)/assert(rom_index==2)）
#    C-2  segment #0 の先頭 4 バイトが ESP_APP_DESC_MAGIC_WORD (0xABCD5432)
#         （esp_image_format.c:767-777 が segment #0 を esp_app_desc_t として読む）
#    C-3  マップされる各セグメントが (file_offs % PAGE) == (vaddr % PAGE)
#         （esp_image_format.c:873-880。factory オフセット 0x10000 は PAGE の倍数
#          なのでイメージ内 file_offs で判定してよい）
#    C-4  エントリ番地が、イメージが実際に配るセグメントのどれかに載っていること
#    C-5  RAM セグメントが bootloader の iram_loader_seg（LOADER_SEG）に届かないこと
#    C-6  RAM セグメントの内容が ELF の .data の実バイト列と一致すること
#         （esptool の既定は ELF section の sh_addr（VMA）でセグメントを組む。
#          esp32c5_xip.ld の .data は LMA==VMA。C6 段2 の設計判断参照）
#    C-7  2 本の mapped セグメントの MMU ページ範囲が重ならないこと
#    C-8  app_xip.bin の総バイト数が factory パーティションのサイズ以下
#         （esp/boot/seam_c5/partitions.csv の factory 行から読む。無ければ fail closed）
#    C-9  （C5 で追加）イメージヘッダの chip_id が ESP_CHIP_ID_ESP32C5（0x0017、
#         bootloader_support/include/esp_app_format.h:28）で、DUT の efuse リビジョン
#         （段0 実測 rev v1.0 = 100、DUT_REV_FULL で上書き可）が
#         [min_chip_rev_full, max_chip_rev_full] に入ること
#         （bootloader_common_check_chip_validity / _check_chip_revision_validity。
#          esptool の --min-rev-full/--max-rev-full の既定値で C5 が弾かれないかを
#          焼く前に確かめる）
#
#  **常に PASS する検査を作らない**ための注記: 各条件は「本数」「値」を実測から
#  取って比較している。positive control（条件を崩したイメージで実際に落ちること）は
#  非公開作業記録/20260915-c5-plan/stage2/logs/positive-control.txt に実演を置く。
#
set -u

ELF="${1:-}"
OUT="${2:-}"
PY="${PY:-}"
PAGE="${PAGE:-0x10000}"
OBJCOPY="${OBJCOPY:-riscv32-esp-elf-objcopy}"
CHIP=esp32c5

die() { echo "[c5-seam-image] NG: $*" >&2; exit 1; }

[ -n "$ELF" ] && [ -f "$ELF" ] || die "ELF が無い: $ELF"
[ -n "$OUT" ] || die "出力先が空"
[ -n "$PY" ] && [ -x "$PY" ] || die "esptool 用 python が無い: $PY"

mkdir -p "$(dirname "$OUT")" || die "出力先を作れない"

#  ---- C-8 のための factory パーティション長（fail closed）----
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(dirname "$SCRIPT_DIR")"
PARTCSV="${PARTCSV:-$REPO_DIR/esp/boot/seam_c5/partitions.csv}"
[ -n "$PARTCSV" ] && [ -f "$PARTCSV" ] || die "partitions.csv が無い（C-8 を検査できない）: $PARTCSV"
FACTORY_LEN_HEX="$(awk -F',[[:space:]]*' \
    '$1=="factory" && $2=="app" && $3=="factory" { gsub(/[[:space:]]+$/,"",$5); print $5 }' \
    "$PARTCSV")"
[ -n "$FACTORY_LEN_HEX" ] || die "partitions.csv に factory,app,factory 行が無い（C-8 を検査できない）: $PARTCSV"

#  ---- elf2image ----
#  --min-rev-full は付けない（esptool の既定に任せ、結果のヘッダ値を C-9 で
#  DUT の rev 100 と突き合わせる。弾かれるなら明示する）。
LOG="$OUT.elf2image.log"
if ! "$PY" -m esptool --chip "$CHIP" elf2image \
        --flash_mode dio --flash_freq 80m --flash_size 4MB \
        -o "$OUT" "$ELF" > "$LOG" 2>&1; then
    sed 's/^/    /' "$LOG" >&2
    die "elf2image が失敗した（$LOG）"
fi
[ -f "$OUT" ] || die "elf2image が出力を作らなかった（$LOG）"

#  ---- イメージを直読して検査する（esptool の判定文字列に依存しない）----
PAGE="$PAGE" ELF="$ELF" OBJCOPY="$OBJCOPY" FACTORY_LEN_HEX="$FACTORY_LEN_HEX" "$PY" - "$OUT" <<'PYEOF'
import os, struct, subprocess, sys

path = sys.argv[1]
img  = open(path, 'rb').read()
elf_path = os.environ['ELF']

MAGIC        = 0xE9
APPDESC_MAGIC= 0xABCD5432
DROM_LOW, DROM_HIGH   = 0x42000000, 0x44000000   # soc.h:148-153（C5 は D/I 同一窓、32MiB 固定窓）
IRAM_LOW, IRAM_HIGH   = 0x40800000, 0x40860000   # soc.h:158-161（384 KiB）
LOADER_SEG            = 0x4084E5A0               # bootloader.ld:48 の ASSERT（Task 1 の bootloader）
CHIP_ID_ESP32C5       = 0x0017                   # esp_app_format.h:28
DUT_REV_FULL          = int(os.environ.get('DUT_REV_FULL', '100'), 0)   # 段0 実測 rev v1.0
PAGE                  = int(os.environ.get('PAGE', '0x10000'), 0)

def ng(msg):
    print("[c5-seam-image] NG: " + msg, file=sys.stderr)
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
    if DROM_LOW <= load < DROM_HIGH:
        mapped.append((i, load, data_off, dlen))
    elif load < 0x10000000:
        #  esptool が MMU 整合のために差し込む padding セグメント（load=0）。
        pad.append((i, load, data_off, dlen))
    else:
        ram.append((i, load, data_off, dlen))
    off = data_off + dlen

print("[c5-seam-image] segments=%d entry=0x%08x mapped=%d ram=%d pad=%d"
      % (segs, entry, len(mapped), len(ram), len(pad)))
for i, load, fo, dlen in mapped:
    print("[c5-seam-image]   mapped seg%d load=0x%08x file_offs=0x%06x len=%d" % (i, load, fo, dlen))
for i, load, fo, dlen in ram:
    print("[c5-seam-image]   ram    seg%d load=0x%08x file_offs=0x%06x len=%d" % (i, load, fo, dlen))
for i, load, fo, dlen in pad:
    print("[c5-seam-image]   pad    seg%d load=0x%08x file_offs=0x%06x len=%d (esptool の整合用 / bootloader は捨てる)" % (i, load, fo, dlen))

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

#  C-3: (file_offs % PAGE) == (vaddr % PAGE)
for i, load, fo, dlen in mapped:
    if (fo % PAGE) != (load % PAGE):
        ng("seg%d の MMU 整合が崩れている: file_offs%%page=0x%x vaddr%%page=0x%x (page=0x%x)"
           % (i, fo % PAGE, load % PAGE, PAGE))

#  C-4: エントリが、実際に配るセグメントのどれかに載っていること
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

#  C-6: RAM セグメントの内容が ELF の .data と一致する（esptool が正しく
#      VMA ベースで内容を詰めていることの直接照合。objcopy で ELF から
#      .data の生バイト列を取り出し、イメージ中の対応セグメントと突き合わせる）
#
#  C6 段4 fix wave 1 (D2, Codex #3 / Fable Low-3): 従来の `if raw:` は
#  objcopy が空を返す（セクション名の指定ミス等）と C-6 を黙って
#  スキップしていた（何も検査せず OK 扱い）。本 seam の ld スクリプト
#  （esp32c5_xip.ld）は .data を RAM 常駐の唯一のロード可能セクションとして
#  設計しており（.bss/.tbss は NOLOAD）、.data の先頭に番兵 LONG(0) を置く
#  ため、.data が空になることは想定していない --
#  空は「検査できなかった」を意味するので、ここで確定的に落とす
#  （fail closed。この前提が崩れているなら報告に書く）。
#  また、ld 上は .data だけがロード可能な RAM セクションのため ram は
#  構造的に1本のはずだが、決め打ちで ram[0] だけを見るのはやめ、
#  全 ram セグメントを .data セクションの VMA からのオフセットで
#  対応づけて突き合わせる（複数本になっても対応できる）。
#
#  C6 段4 fix wave 1 round 2（Important #1）: 上の抽出処理と空チェックを
#  `if ram:` の中に置いていたため、esptool が空/ゼロ長セクションを
#  イメージから丸ごと落とす仕様（bin_image.py "Skip sections with
#  lma == 0 or size == 0"）と組み合わさると `ram == []` になり、
#  C-6 の一切（この空チェックも含めて）が黙ってスキップされたまま
#  「C-1 - C-8 すべて満たす」を印字してしまっていた。抽出処理そのものを
#  `if ram:` の外へ出して無条件に実行し、`ram` が空であること自体も
#  独立した fail-closed 条件にする。
objcopy = os.environ.get('OBJCOPY', 'riscv32-esp-elf-objcopy')
try:
    raw = subprocess.run(
        [objcopy, "-O", "binary", "--only-section=.data",
         elf_path, "/dev/stdout"],
        capture_output=True, check=True).stdout
except (FileNotFoundError, subprocess.CalledProcessError) as e:
    ng("objcopy で ELF .data を取り出せない（C-6 を検査できない）: %s" % e)
if not raw:
    ng("ELF の .data セクションが空（seam の ld 設計上ここが空になることは"
       "想定していない。--only-section=.data の指定ミスやリンクの変化を"
       "見逃さないよう、空のまま C-6 を通すのをやめた）")
if not ram:
    ng("イメージ中の RAM セグメントが 0 本（seam の設計は .data の RAM "
       "セグメントを前提にしている。ELF の .data は非空なのに esptool が "
       "イメージへセグメントとして含めなかった、という食い違いの可能性が "
       "あるため、ram=[] のまま C-6 を通過させない）")

#  .data セクションの VMA を readelf -S で読む（ram セグメントの
#  load 番地から .data 内オフセットへ変換するため）。
readelf = os.environ.get('READELF') or objcopy.replace('objcopy', 'readelf')
try:
    sec = subprocess.run([readelf, "-S", "-W", elf_path],
                          capture_output=True, check=True).stdout.decode()
except (FileNotFoundError, subprocess.CalledProcessError) as e:
    ng("readelf で ELF のセクションヘッダを読めない（C-6 を検査できない）: %s" % e)
data_vma = None
for line in sec.splitlines():
    parts = line.split()
    # 例: "[ 5] .data  PROGBITS  40800000  001000  0001a0 00  WA 0 0 8"
    # readelf -W は "[ N]" の間に空白を入れるため split() では2トークンに
    # 割れる（幅揃えの都合で N の桁数によりトークン数が変わる）。
    # 決め打ちの固定位置ではなく、セクション名 ".data" を探してその
    # 直後の2トークン（Type, Addr）を読む。
    if ".data" in parts:
        idx = parts.index(".data")
        if idx + 2 < len(parts) and parts[idx + 1] == "PROGBITS":
            data_vma = int(parts[idx + 2], 16)
            break
if data_vma is None:
    ng("readelf の出力に .data セクションが見つからない（C-6 を検査できない）")

for i, load, fo, dlen in ram:
    off = load - data_vma
    if off < 0 or off + dlen > len(raw):
        ng("ram seg%d [0x%08x,+%d) が ELF .data [0x%08x,+%d) の範囲に収まらない"
           % (i, load, dlen, data_vma, len(raw)))
    expect = raw[off:off+dlen]
    img_data = img[fo:fo+dlen]
    if img_data != expect:
        ng("ram seg%d の内容が ELF .data の実バイト列と一致しない"
           "（esptool がセグメントを正しく詰めていない可能性。"
           "len(seg)=%d len(elf .data slice)=%d）" % (i, len(img_data), len(expect)))
    print("[c5-seam-image]   C-6 OK: ram seg%d の内容が ELF .data[0x%x:0x%x] と一致（%d bytes）"
          % (i, off, off + dlen, dlen))

#  C-7: mapped 2 本（C-1 で本数確定済み）の MMU ページ範囲が重ならないこと
def page_range(load, dlen):
    lo = load & ~(PAGE - 1)
    hi = (load + dlen - 1) & ~(PAGE - 1)
    return lo, hi

(i0, load0, fo0, dlen0), (i1, load1, fo1, dlen1) = mapped[0], mapped[1]
lo0, hi0 = page_range(load0, dlen0)
lo1, hi1 = page_range(load1, dlen1)
if not (hi0 < lo1 or hi1 < lo0):
    ng("seg%d のページ範囲[0x%08x,0x%08x]と seg%d のページ範囲[0x%08x,0x%08x]が重なる"
       % (i0, lo0, hi0, i1, lo1, hi1))
print("[c5-seam-image]   C-7 OK: seg%d ページ範囲[0x%08x,0x%08x] と seg%d ページ範囲[0x%08x,0x%08x] は排他"
      % (i0, lo0, hi0, i1, lo1, hi1))

#  C-8: app_xip.bin の総バイト数が factory パーティションのサイズ以下
#  （C6 段4 fix wave 1、D1。FACTORY_LEN_HEX は呼び出し元シェルが
#  esp/boot/seam_c5/partitions.csv から読んで渡す。長さ 0 や未設定は
#  ここに来る前に呼び出し元が fail closed で止めている）。
factory_len = int(os.environ['FACTORY_LEN_HEX'], 0)
used = len(img)
if used > factory_len:
    ng("app_xip.bin が %d bytes で factory パーティション長 %d bytes を超える"
       "（超過 %d bytes。esp/boot/seam_c5/partitions.csv の factory 行参照）"
       % (used, factory_len, used - factory_len))
print("[c5-seam-image]   C-8 OK: app_xip.bin %d/%d bytes（空き %d bytes）"
      % (used, factory_len, factory_len - used))

#  C-9: イメージヘッダの chip_id / min,max_chip_rev_full（esp_image_header_t、
#      esp_app_format.h: chip_id は offset 12（u16）、min_chip_rev_full は 15（u16）、
#      max_chip_rev_full は 17（u16））
chip_id = struct.unpack('<H', img[12:14])[0]
min_rev = struct.unpack('<H', img[15:17])[0]
max_rev = struct.unpack('<H', img[17:19])[0]
if chip_id != CHIP_ID_ESP32C5:
    ng("イメージヘッダの chip_id が ESP32-C5(0x%04x) でない: 0x%04x（bootloader は mismatch chip ID で拒否する）"
       % (CHIP_ID_ESP32C5, chip_id))
if not (min_rev <= DUT_REV_FULL <= max_rev):
    ng("DUT の efuse rev %d がイメージの [min_chip_rev_full=%d, max_chip_rev_full=%d] に入らない"
       % (DUT_REV_FULL, min_rev, max_rev))
print("[c5-seam-image]   C-9 OK: chip_id=0x%04x min_chip_rev_full=%d <= DUT rev %d <= max_chip_rev_full=%d"
      % (chip_id, min_rev, DUT_REV_FULL, max_rev))

print("[c5-seam-image] OK: C-1 - C-9 すべて満たす（mapped=2 / app_desc / MMU 整合 / entry がセグメント上 / loader 非侵食 / RAM内容一致 / ページ排他 / factory 長以内 / chip_id,rev）")
PYEOF
rc=$?
[ "$rc" -eq 0 ] || exit "$rc"

sha="$(sha256sum "$OUT" | cut -d' ' -f1)"
echo "[c5-seam-image] app_xip.bin sha256=$sha"
exit 0
