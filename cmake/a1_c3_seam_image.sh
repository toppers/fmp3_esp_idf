#!/bin/bash
#
#  ESP32-C3 seam: FMP3 の ELF から esp_image（app_xip.bin）を作り、
#  **bootloader が課す条件を満たしているかを焼く前に検査する**（fail-closed）。
#
#  段2（2026-09-13）。cmake/a1_p4_seam_image.sh（P4 版）の写し。正本の計画
#  型: cmake/a1_c6_seam_image.sh（C6 版）。出典の記録は
#  .superpowers/sdd/PLAN-stage2-impl/task-3-brief.md。
#
#  使い方:
#     PY=<esptool python> PAGE=0x10000 bash cmake/a1_c3_seam_image.sh <fmp.elf> <out.bin>
#  PAGE 省略時は 0x10000（Task 2 で読んだ bootloader の CONFIG_MMU_PAGE_SIZE の
#  実測値）。**決め打ちにしない** -- Task 2 の実測値が変わったら呼び出し側
#  （PAGE 環境変数、既定 0x10000）だけを直せばよい。
#
#  検査する条件（すべて esp-idf v5.5.4 の一次資料に対応。C3 も P4/C6 と同じ
#  SOC_MMU_DI_VADDR_SHARED 経路を通ることを bootloader_utility.c:804 の
#  #if で確認済み -- esp-idf/components/soc/esp32c3/include/soc/soc_caps.h）:
#    C-1  flash にマップされるセグメントが **DROM 窓 1 本・IROM 窓 1 本**
#         （bootloader_utility.c:855-898。C3 は assert を持たない別実装を通る）
#    C-2  segment #0 の先頭 4 バイトが ESP_APP_DESC_MAGIC_WORD (0xABCD5432)
#         （esp_image_format.c:767-777 が segment #0 を esp_app_desc_t として読む）
#    C-3  マップされる各セグメントが (file_offs % PAGE) == (vaddr % PAGE)
#         （esp_image_format.c:873-880）。
#          ★C3 は SOC_MMU_PAGE_SIZE_CONFIGURABLE を**定義しない**
#          （esp-idf components/soc/esp32c3/include/soc/soc_caps.h に無い。
#          C6 側にはある＝実測 2026-09-23）ので、app_desc の mmu_page_size は
#          **読まれない**。MMU ページは 64KB 固定（components/soc/Kconfig の
#          MMU_PAGE_SIZE_64KB が既定 y。16/32KB の既定は
#          SOC_MMU_PAGE_SIZE_CONFIGURABLE を条件に持つので C3 では立たない）。
#          ⇒ PAGE=0x10000 は「app_desc と合わせる」ためではなく
#          「チップの固定値」として与える。
#         前提: factory パーティションのフラッシュオフセット 0x10000 は
#         MMU ページ境界（PAGE=0x10000）に整列している。したがって
#         「イメージ内オフセットの合同性」と「絶対フラッシュオフセットの
#         合同性」は一致し、本チェックはイメージ内 file_offs で行ってよい
#         （esp_image_format.c:873 は絶対フラッシュアドレスで判定するが、
#         factory オフセットが PAGE の倍数である限り差は生じない）。
#    C-4  エントリ番地が、イメージが実際に配るセグメントのどれかに載っていること
#    C-5  RAM セグメントが bootloader の iram_loader_seg（LOADER_SEG）に届かないこと
#         （届くと bootloader 自身のロード処理を上書きして死ぬ）
#    C-6  RAM セグメントの内容が ELF の対応セクション（.data 系）の実バイト列と
#         一致すること（**esptool の既定＝--use_segments 無指定は ELF section
#         header の sh_addr（=VMA）を使ってセグメントを組み立てる**ため、C3 の
#         .data はここで RAM セグメントとして正しく内容ごと詰められているはず
#         -- 「詰められていない」場合に static に気づくための追加チェック。
#         esp32c3_xip.ld 冒頭コメント / esptool bin_image.py 1185 行
#         `image.segments = e.segments if args.use_segments else e.sections` 参照）
#    C-7  C-1 で確定した 2 本の mapped セグメントの MMU ページ範囲
#         [vaddr & ~(PAGE-1), (vaddr+len-1) & ~(PAGE-1)] が重ならないこと
#         （重なると一方のページが他方の内容で上書きされ、bootloader が
#          マップした DROM 窓の中身が意図と異なるものになる）
#    C-8  app_xip.bin の総バイト数が factory パーティションのサイズ以下
#         （超えると esptool 書込み自体は通っても、実機で factory の外側へ
#          はみ出した部分が次のパーティション(nvs 等、本 C3 レイアウトでは
#          パーティションテーブルより後ろの空き領域)を破壊する。段4 fix
#          wave 1 (D1, Codex #3 / Fable Low-3): 従来は 0x100000 を決め打ちして
#          いたのをやめ、esp/boot/seam_c3/partitions.csv の
#          `factory, app, factory, <off>, <len>` 行から実際の長さを読む
#          -- パーティションレイアウトを変えたときに検査が黙って古い値の
#          ままにならないようにするため。行が無ければ fail closed（検査
#          できないのに OK を出さない）。
#
#  **常に PASS する検査を作らない**ための注記: 各条件は「本数」「値」を実測から
#  取って比較している。positive control（条件を崩したイメージで実際に落ちること）は
#  段2 README / 非公開作業記録/20260913-c6-stage2/logs/positive-control.txt に実演を置いた。
#
set -u

ELF="${1:-}"
OUT="${2:-}"
PY="${PY:-}"
PAGE="${PAGE:-0x10000}"
OBJCOPY="${OBJCOPY:-riscv32-esp-elf-objcopy}"
CHIP=esp32c3

die() { echo "[c3-seam-image] NG: $*" >&2; exit 1; }

[ -n "$ELF" ] && [ -f "$ELF" ] || die "ELF が無い: $ELF"
[ -n "$OUT" ] || die "出力先が空"
[ -n "$PY" ] && [ -x "$PY" ] || die "esptool 用 python が無い: $PY"

mkdir -p "$(dirname "$OUT")" || die "出力先を作れない"

#  ---- C-8 のための factory パーティション長（fail closed）----
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(dirname "$SCRIPT_DIR")"
PARTCSV="${PARTCSV:-$REPO_DIR/esp/boot/seam_c3/partitions.csv}"
[ -n "$PARTCSV" ] && [ -f "$PARTCSV" ] || die "partitions.csv が無い（C-8 を検査できない）: $PARTCSV"
FACTORY_LEN_HEX="$(awk -F',[[:space:]]*' \
    '$1=="factory" && $2=="app" && $3=="factory" { gsub(/[[:space:]]+$/,"",$5); print $5 }' \
    "$PARTCSV")"
[ -n "$FACTORY_LEN_HEX" ] || die "partitions.csv に factory,app,factory 行が無い（C-8 を検査できない）: $PARTCSV"

#  ---- elf2image ----
#  --min-rev-full は付けない。M5Stamp-C3 は rev v0.3 の板だが、P4 の
#  ような初期シリコン制約（esptool 既定リビジョン範囲での拒否）が
#  無いため（bootloader ログの chip revision で確認する運用。Task 5 で
#  bootloader が実際に拒否するようなら、そこで min-rev-full を足す）。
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
#  ★C3 は IROM と DROM が**別窓**（C6/C5 は同一窓、P4 も同一）。
#  soc.h:152-155 の実測: DROM 0x3C000000..0x3C800000 / IROM 0x42000000..0x42800000。
#  「flash にマップされるセグメント」はこの 2 窓のどちらかに載る。
DROM_LOW, DROM_HIGH   = 0x3C000000, 0x3C800000   # soc.h:152-153
IROM_LOW, IROM_HIGH   = 0x42000000, 0x42800000   # soc.h:154-155
RAM_LOW,  RAM_HIGH    = 0x3FC80000, 0x3FCE0000   # soc.h:162-163（SOC_DRAM_LOW/HIGH）
#  bootloader の iram_loader_seg 開始（DRAM 視点）。
#  bootloader.ld（esp32c3）の実測から:
#    usable_dram_end 0x3fcdc710 - stack_overhead 0x2000 = dram_seg_end 0x3fcda710
#    - dram_seg_len 0x5000 = dram_seg_start 0x3fcd5710
#    - iram_loader_seg_len 0x7000 = 0x3fcce710（DRAM 視点）
#  memory.ld.in の SRAM_DRAM_END（0x403CE710 - 0x700000）と一致する。
LOADER_SEG            = 0x3FCCE710
PAGE                  = int(os.environ.get('PAGE', '0x10000'), 0)

def ng(msg):
    print("[c3-seam-image] NG: " + msg, file=sys.stderr)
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
    if (DROM_LOW <= load < DROM_HIGH) or (IROM_LOW <= load < IROM_HIGH):
        mapped.append((i, load, data_off, dlen))
    elif load < 0x10000000:
        #  esptool が MMU 整合のために差し込む padding セグメント（load=0）。
        pad.append((i, load, data_off, dlen))
    else:
        ram.append((i, load, data_off, dlen))
    off = data_off + dlen

print("[c3-seam-image] segments=%d entry=0x%08x mapped=%d ram=%d pad=%d"
      % (segs, entry, len(mapped), len(ram), len(pad)))
for i, load, fo, dlen in mapped:
    print("[c3-seam-image]   mapped seg%d load=0x%08x file_offs=0x%06x len=%d" % (i, load, fo, dlen))
for i, load, fo, dlen in ram:
    print("[c3-seam-image]   ram    seg%d load=0x%08x file_offs=0x%06x len=%d" % (i, load, fo, dlen))
for i, load, fo, dlen in pad:
    print("[c3-seam-image]   pad    seg%d load=0x%08x file_offs=0x%06x len=%d (esptool の整合用 / bootloader は捨てる)" % (i, load, fo, dlen))

#  C-1: DROM 窓 1 本・IROM 窓 1 本ちょうど
#
#  ★C6 と条件が違う。C6 は SOC_MMU_DI_VADDR_SHARED を定義するので
#  bootloader_utility.c:804-854 の実装（`assert(rom_index == 2)` を持つ）を通るが、
#  **C3 は同マクロを定義しない**（soc_caps.h に無い。C6 側にはある＝実測
#  2026-09-23）ので 855-898 の別実装を通る。そちらは assert を持たず、
#  DROM 窓・IROM 窓から 1 本ずつ拾い、2 本目が来ても
#  ESP_EARLY_LOGE を出して**黙って上書きする**。
#  ⇒ 「2 本ちょうど」ではなく「**各窓ちょうど 1 本**」が正しい条件。
#  （bootloader.elf に "rom_index == 2" の文字列が無いのは C3 では正常。
#   ビルダ esp/boot/build_seam_c3_bootloader_esp32c3.sh が ABSENT と報告する。）
drom_segs = [m for m in mapped if DROM_LOW <= m[1] < DROM_HIGH]
irom_segs = [m for m in mapped if IROM_LOW <= m[1] < IROM_HIGH]
if len(drom_segs) != 1 or len(irom_segs) != 1:
    ng("flash マップセグメントが DROM=%d 本 / IROM=%d 本（各窓ちょうど 1 本が要る。"
       "bootloader_utility.c:855-898）" % (len(drom_segs), len(irom_segs)))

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
    if not (RAM_LOW <= load < RAM_HIGH):
        ng("ram seg%d の load 0x%08x が内蔵 SRAM の外" % (i, load))
    end = load + dlen
    if end > LOADER_SEG:
        ng("ram seg%d が 0x%08x まで伸びており bootloader の iram_loader_seg(0x%08x) を侵す"
           % (i, end, LOADER_SEG))

#  C-6: RAM セグメントの内容が ELF の .data と一致する（esptool が正しく
#      VMA ベースで内容を詰めていることの直接照合。objcopy で ELF から
#      .data の生バイト列を取り出し、イメージ中の対応セグメントと突き合わせる）
#
#  段4 fix wave 1 (D2, Codex #3 / Fable Low-3): 従来の `if raw:` は
#  objcopy が空を返す（セクション名の指定ミス等）と C-6 を黙って
#  スキップしていた（何も検査せず OK 扱い）。本 seam の ld スクリプト
#  （esp32c3_xip.ld）は .data を RAM 常駐の唯一のロード可能セクションとして
#  設計しており（.bss/.tbss は NOLOAD）、seam_c3_app_desc 等が
#  __attribute__((section(".data"))) で明示配置されている（esp/boot/
#  seam_c3_entry.S）ため、.data が空になることは想定していない --
#  空は「検査できなかった」を意味するので、ここで確定的に落とす
#  （fail closed。この前提が崩れているなら報告に書く）。
#  また、ld 上は .data だけがロード可能な RAM セクションのため ram は
#  構造的に1本のはずだが、決め打ちで ram[0] だけを見るのはやめ、
#  全 ram セグメントを .data セクションの VMA からのオフセットで
#  対応づけて突き合わせる（複数本になっても対応できる）。
#
#  段4 fix wave 1 round 2（Important #1）: 上の抽出処理と空チェックを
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
    print("[c3-seam-image]   C-6 OK: ram seg%d の内容が ELF .data[0x%x:0x%x] と一致（%d bytes）"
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
print("[c3-seam-image]   C-7 OK: seg%d ページ範囲[0x%08x,0x%08x] と seg%d ページ範囲[0x%08x,0x%08x] は排他"
      % (i0, lo0, hi0, i1, lo1, hi1))

#  C-8: app_xip.bin の総バイト数が factory パーティションのサイズ以下
#  （段4 fix wave 1、D1。FACTORY_LEN_HEX は呼び出し元シェルが
#  esp/boot/seam_c3/partitions.csv から読んで渡す。長さ 0 や未設定は
#  ここに来る前に呼び出し元が fail closed で止めている）。
factory_len = int(os.environ['FACTORY_LEN_HEX'], 0)
used = len(img)
if used > factory_len:
    ng("app_xip.bin が %d bytes で factory パーティション長 %d bytes を超える"
       "（超過 %d bytes。esp/boot/seam_c3/partitions.csv の factory 行参照）"
       % (used, factory_len, used - factory_len))
print("[c3-seam-image]   C-8 OK: app_xip.bin %d/%d bytes（空き %d bytes）"
      % (used, factory_len, factory_len - used))

print("[c3-seam-image] OK: C-1 - C-8 すべて満たす（mapped=2 / app_desc / MMU 整合 / entry がセグメント上 / loader 非侵食 / RAM内容一致 / ページ排他 / factory 長以内）")
PYEOF
rc=$?
[ "$rc" -eq 0 ] || exit "$rc"

sha="$(sha256sum "$OUT" | cut -d' ' -f1)"
echo "[c3-seam-image] app_xip.bin sha256=$sha"
exit 0
