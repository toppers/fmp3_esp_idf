# RISC-V 4 チップ（C3 / C5 / C6 / P4）の OS 側の違い

本リポジトリが FMP3 を載せている RISC-V チップ 4 種の、**OS 側（`fmp3_core` の
arch 共通部・`fmp3/arch/riscv_gcc/<chip>` の chip 層・`fmp3/target/<board>` の
target 層）から見た違い**を 1 枚に整理する。チップ別の到達点と経緯は
`docs/status.md` の各節に、移植の作業記録は `非公開作業記録/` にある。ここは
**横断比較だけ**を持つ（両方に書くと片方が古くなる）。

- 作成: 2026-09-24。C3 の移植（`非公開作業記録/20260923-c3-plan/`）で「C6 の差分を
  そのまま当てると嘘になる」箇所が 5 件出たことが動機。
- 値の出どころ: `esp-idf` submodule **v5.5.4（`735507283d`）** のヘッダと、
  本リポジトリの chip/target 層。**下の「測り方」で再測できる**ので、
  IDF を上げたら数字を信じる前に測り直すこと。

## 測り方（この表の再現手順）

```bash
#  ISA
for c in esp32c3 esp32c5 esp32c6 esp32p4; do
  grep -m1 'set(FMP3_RISCV_MARCH' fmp3/arch/riscv_gcc/$c/chip.cmake; done
#  アドレス窓・CPU 機能
for c in esp32c3 esp32c5 esp32c6 esp32p4; do
  grep -E 'define SOC_(IROM|DROM|IRAM|DRAM)_(LOW|HIGH) ' \
       esp-idf/components/soc/$c/include/soc/soc.h
  grep -o 'SOC_CPU_HAS_[A-Z_]*' esp-idf/components/soc/$c/include/soc/soc_caps.h | sort -u
  grep -c 'SOC_MMU_DI_VADDR_SHARED\|SOC_MMU_PAGE_SIZE_CONFIGURABLE' \
       esp-idf/components/soc/$c/include/soc/soc_caps.h; done
#  bootloader オフセット
grep -A5 'config BOOTLOADER_OFFSET_IN_FLASH' \
     esp-idf/components/bootloader/Kconfig.projbuild
```

## 系譜 — 違いの多くはここから来る

| チップ | chip 層の出自 |
| --- | --- |
| **P4** | **TOPPERS/FMP3 本家の pristine**（`fmp3_core` submodule の複製）。唯一「上流そのもの」 |
| **C6** | `asp3_core 9904a444` の C6 層 → FMP3 化 |
| **C3** | `asp3_core 9904a444` の C3 層 → FMP3 化（C6 の差分を手本に） |
| **C5** | **合成**: P4 の CLIC 骨格 ＋ C6 の USJ/systimer/target。asp3 の C5 は「値と罠の正本」として読むだけ |

C6 の割込み層のコメントに「C3 の `intmtx_kernel_impl.h` をそのまま踏襲した」とある。
**C3 は C6 の祖先**であって、後から足した新しい枝ではない。

## 一枚表

| | **C3** | **C5** | **C6** | **P4** |
| --- | --- | --- | --- | --- |
| `-march` | `rv32imc_zicsr_zifencei` | `rv32imac_zicsr_zifencei` | `rv32imac_zicsr_zifencei` | `rv32imafc_..._xesppie` |
| **A 拡張** | **無し** | あり | あり | あり |
| FPU (`SOC_CPU_HAS_FPU`) | 無し | 無し | 無し | **あり**（ABI `ilp32f`） |
| コア数（既定） | 1 | 1 | 1 | **2** |
| 割込み | **INTMTX**（SYSTEM 基底） | **CLIC**（C5 専用実装） | **INTMTX**（INTPRI 基底） | **CLIC**（上流） |
| `mie` / `mip` CSR | **未実装＝触ると不正命令例外** | 実装 | 実装 | 実装 |
| 時計 | SYSTIMER（target 層） | SYSTIMER（target 層） | SYSTIMER（target 層） | **mtimer / CLINT（chip 層）** |
| IPI | 無し | 無し | 無し | **CLINT IPI** |
| **仮想記憶 MMU** | **無し**（4 チップとも） | 同左 | 同左 | 同左 |
| 物理メモリ保護 | PMP のみ（**`SOC_CPU_HAS_PMA` 無し**） | PMP + **PMA** | PMP + **PMA** | PMP + **PMA** |
| IROM / DROM | **0x42000000 / 0x3C000000 ＝別窓** | 同一窓 | 同一窓 | 同一窓 (0x40000000) |
| DRAM / IRAM | **0x3FC80000 / 0x4037C000 ＝別視点** | 同一 (0x40800000) | 同一 (0x40800000) | 同一 (0x4FF00000) |
| **フラッシュ MMU**: I/D 窓共有 (`SOC_MMU_DI_VADDR_SHARED`) | **無し** | あり | あり | あり |
| **フラッシュ MMU**: ページサイズ | 64KB 固定 | 64KB 固定 | **可変**（`..._CONFIGURABLE`） | 64KB 固定 |
| bootloader オフセット | 0x0 | **0x2000** | 0x0 | **0x2000** |
| 受け渡し CPU クロック | 160 MHz（昇圧不要） | 80 -> **240** 昇圧 | 80 -> **160** 昇圧 | 90 -> **360** 昇圧 |
| target 層 | `esp32c3_gcc` | `m5stampc5_gcc` | `m5nanoc6_gcc` | `m5stamp_esp32p4_gcc` |

## MMU について（誤読しやすいので明記する）

**表の「MMU」2 行はフラッシュキャッシュの MMU のことで、仮想記憶ではない。**

- `soc/mmu.h` の冒頭は `/* Defined for flash mmap */`。中身は
  `SOC_MMU_PAGES_PER_REGION` / `SOC_MMU_IROM0_PAGES_*` / `SOC_MMU_DROM0_PAGES_*`
  ——外部フラッシュの物理ページを IROM/DROM 窓へ割り付ける対応表である。
- esp-idf の RISC-V コンポーネントに **`satp` / `Sv32` / `sfence.vma` は 1 つも無い**
  （実測 0 件）。ページング機構そのものが存在しない。
- CPU 側の保護は **PMP**（標準 RISC-V の `pmpaddr*` / `pmpcfg*`）と **PMA**
  （Espressif 拡張）。どちらも**物理アドレスに対する保護**でアドレス変換をしない。

したがって 4 チップとも、アドレス空間は**フラットな物理アドレス**であり、FMP3 は
machine モードで動く。タスクごとの仮想空間もページフォルトも無い。
フラッシュだけが変換を通る（`0x42000000` / `0x3C000000` へのアクセスが
フラッシュの物理オフセットへ写る）。

**FMP3 自身は RISC-V 4 チップでこの MMU を触らない。** seam では bootloader が
写し終えた状態で制御を受け取るだけである（`fmp3/arch/riscv_gcc/*/` に MMU 操作
コードは無く、P4 の設計文書に説明があるのみ）。画像検査 C-3 の
「`file_offs % PAGE == vaddr % PAGE`」は、その bootloader の写し方へ像を
合わせるための条件である。
**Xtensa（S3）だけは例外**で、`esp/boot/flash_cache_init.c` の `flash_xip_map` が
自分で MMU を再設定する（Direct Boot 由来の経路）。

## OS 側コードのどこが分岐するか

### `fmp3_core`（カーネル共通部）— 分岐があるのは C3 だけ

`arch/riscv_gcc/common/{riscv_insn.h, core_sil.h}` の
`#if !defined(__riscv_atomic)`。A 拡張が無いので `amoswap` も `lr/sc` も
**命令として存在せず**、mstatus.MIE を落とした read-modify-write で代替する。
単一プロセッサでのみ正しいので `TNUM_PRCID >= 2` は `#error` で止める。
他の 3 チップはこの分岐に入らず、生成コードは 1 バイトも変わらない
（C6 の stage を pin 前後で建て直して実証済み）。
`fmp3_core/DIVERGENCE_MAP.md` に申告してある。

### `start.S` — P4 だけ共通実装をそのまま使う

C3/C5/C6 は共通 `start.S` の複製 `chip_start.S` を持つ。理由は 2 つ。

1. 共通 `start.S` の FPU 初期化（`fscsr`）が F 拡張なしではアセンブルできない
   ので `#ifdef __riscv_flen` で囲う必要がある。
2. **C3 はさらに `mie` / `mip` 書込みを外す必要がある**
   （`#ifndef TOPPERS_OMIT_MIE_INIT`）。出典 asp3 の共通 `start.S` はこの分岐を
   持っていたが、複製元にした `fmp3_core` の共通 `start.S` には無い。

P4 は FPU を持つので共通 `start.S` をそのまま使う。

### 割込み層 — 2 系統 × 2 実装

| 系統 | チップ | 実体 |
| --- | --- | --- |
| INTMTX | C3 / C6 | `intmtx_kernel_impl.h`（C3 が原型、C6 がその踏襲） |
| CLIC | C5 / P4 | P4 は上流 `clic_kernel_impl.h`、C5 は独自 `esp32c5_clic_kernel_impl.h` |

同じ INTMTX 系でも**レジスタの基底が違う**。FROM_CPU ソフトウェア割込みは
C3 が `ESP32C3_SYSTEM_*`、C6 が `ESP32C6_INTPRI_*`。

### リンカスクリプト — C3 だけ MEMORY が 2 本

IROM と DROM が別窓なので、seam の ld は `FLASH_CODE` / `FLASH_RODATA` に割る。
`.flash_rodata_dummy` の役割も C3 だけ変わる——DROM 側で `.text` が占める分を
空読みして進める必要がある（esp-idf `sections.ld.in` と同じ形）。
他の 3 チップは領域が 1 本で足りる。

### bootloader が課す条件 — C3 だけ別の実装を通る

`bootloader_utility.c` の `unpack_load_app` は `SOC_MMU_DI_VADDR_SHARED` で
2 実装に分かれる。**C3 はこのマクロを定義しない**ので 855-898 行の方を通り、
そちらは `assert(rom_index == 2)` を**持たず**、DROM 窓・IROM 窓から 1 本ずつ
拾って 2 本目は `ESP_EARLY_LOGE` を出して黙って上書きする。

⇒ 画像検査 C-1 の正しい条件は「ちょうど 2 本」ではなく「**各窓ちょうど 1 本**」。
bootloader ビルダが報告する `assert(rom_index == 2)` の **ABSENT は C3 では正常**
（C6 の LIVE と混同しないこと）。

### その他

- **IPI は P4 だけ**（CLINT）。単一コアの 3 チップには無い。
- **時計の置き場所が P4 だけ違う**。C3/C5/C6 は SYSTEM TIMER を target 層の
  `target_timer.h` で叩くが、P4 は mtimer を chip 層の `chip_timer.h` で持つ。
- **コンソールは 4 チップとも USB Serial/JTAG が既定**（UART ブリッジを持たない
  板を前提にしている）。

## 「同じに見えて違う」— 機械置換が作る嘘

C6 の差分を機械的に C3 へ当てて、**5 件**の嘘を作った。**どれもコンパイルは通るか、
通っても動かない**。

| 当てた結果 | 実際 |
| --- | --- |
| `-march=rv32imac` | C3 に A 拡張は無い |
| `ESP32C3_INTPRI_*` | **存在しない名前**（C3 は SYSTEM 基底） |
| クロックを `ESP32C3_PCR_*` で読む | **PCR は C6 で導入されたブロック**で C3 に無い |
| `ETS_GPIO_INTR_SOURCE == 30` | C3 は **16**。enum の位置なのでチップごとに違い、**通るが何も配送されない** |
| MSPI パッド範囲 `CS0..MOSI` | C3 は **HD(12)..MISO(17)**（端が違う） |

逆に **C6 側に在って移し忘れる**ものもある（`test_ovr` で `syssvc/serial(_cfg).c` を
SOURCES から外す是正ブロック）。

**当てたあとに「その名前が移植先に実在するか」を `grep -c` で確かめる**のが唯一
効いた手である。`_Static_assert` で固定できる値（割込みソース番号・パッド番号・
GPIO 本数）は固定しておくと、次に誰かが写したときにビルドが止まる。

## 関連

- チップ別の到達点: `docs/status.md` の「ESP32-C3」「ESP32-C5」「ESP32-C6」各節
- 移植の作業記録: `非公開作業記録/20260923-c3-plan/`・`非公開作業記録/20260915-c5-plan/`・
  `非公開作業記録/20260913-c6-*`・`非公開作業記録/20260814-p4-integration-plan/`
- 各層の出自と改変: 各 `fmp3/arch/riscv_gcc/<chip>/IMPORT_PROVENANCE.md` と
  `fmp3/target/<board>/IMPORT_PROVENANCE.md`
- `fmp3_core` への乖離（C3 の非アトミック経路）: `fmp3/fmp3_core/DIVERGENCE_MAP.md`
