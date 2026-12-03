# `arch/riscv_gcc/esp32c3/`（C3 chip 依存部）の出典と改変

- 出典: asp3_core `9904a444`（`~/TOPPERS/asp3_esp_idf/asp3/asp3_core`）の
  `arch/riscv_gcc/esp32c3/`（22 ファイル）。取込み 2026-09-23（段1）。
- 型: C6（`fmp3/arch/riscv_gcc/esp32c6/`）の ASP3→FMP3 差分をそのまま当てた。
  **C6 と C3 でレジスタ名が違う箇所がある**ので、機械的に当てたあとは
  `grep -c` で「その名前が C3 側に実在するか」を必ず確かめること
  （実際に `ESP32C3_INTPRI_CPU_INTR_FROM_CPU_0` という存在しない名前を
  作ってしまった。C3 は SYSTEM ベース、C6 は INTPRI ベース）。
- 監査: C6 と同じく本段では pristine 監査を置かず、下表で改変を申告する。
- 出典側との照合コマンド:
  `diff -u ~/TOPPERS/asp3_esp_idf/asp3/asp3_core/arch/riscv_gcc/esp32c3/<f> fmp3/arch/riscv_gcc/esp32c3/<f>`

| ファイル | 出典との差 | 理由 |
|---|---|---|
| chip_kernel_impl.h | FMP3 界面（`get_my_prcidx` / `VALID_INTNO(prcid,intno)` / `INTNO_MASK` / `p_intcfg_table` / `chip_mprc_initialize` / `chip_initialize(PCB *)` / `save_context`・`release_context`） | C6 と同型（polarfire_soc の ASP3→FMP3 diff） |
| chip_kernel_impl.c | `chip_mprc_initialize` 追加・`chip_initialize(PCB *)`・`initialize_interrupt(PCB *)` が iprcid で絞る | 同上 |
| chip_support.S | `irc_begin_int` が `inh_table` ではなく `my_pcb` → `PCB_p_inh_tbl` を引く | FMP3 は割込みハンドラテーブルがプロセッサ毎 |
| chip_asm.inc | `my_pid` / `my_pidx` を追加（`mhartid`、C3 は単一コアで常に 0） | `core_asm.inc` の `my_pcb` / `my_istkpt` が使う |
| chip_sil.h | `sil_get_pid` を追加（prcid は 1 オリジン） | `core_sil.h` のスピンロックが使う |
| chip_rename.def / chip_rename.h / chip_unrename.h | `chip_mprc_initialize` を 1 行追加 | — |
| chip_kernel.py | 書き直し（`INTNO_VALID` を prcid 辞書・0..31、`INHNO` に `prcid<<16`、`TargetCheckCfgInt`） | FMP3 の `core_kernel.py` の契約 |
| chip.cmake | 書き直し（`FMP3_*` 変数・共通 PLIC/mtimer を積まない・`FMP3_START_FILES` を `chip_start.S` へ差し替え）。**`-march` は出典どおり `rv32imc_zicsr_zifencei` のまま** | **C6 の `rv32imac` を真似てはいけない**。ESP32-C3 は A 拡張を持たない（実機の ISA が RV32IMC）。A 拡張が要る FMP3 共通部のロックは、`fmp3_core` 側に足した非アトミック経路（`arch/riscv_gcc/common/{riscv_insn.h,core_sil.h}` の `#if !defined(__riscv_atomic)`、DIVERGENCE_MAP.md に申告済み）が肩代わりする |
| chip_start.S | 新規。`fmp3_core/arch/riscv_gcc/common/start.S` の複製＋FPU 初期化を `#ifdef __riscv_flen` で括っただけ | C6 と同じ理由（ESP32-C3 もハードウェア FPU を持たず、共通 `start.S` の FPU 初期化が F 拡張無しで assembler error になる） |
| chip_serial.cfg | `CFG_INT`/`CRE_ISR` を `CLASS(CLS_SERIAL)` で括った（exinf は出典どおり 1 のまま） | FMP3 は `CFG_INT`/`CRE_ISR` がクラスに属することを要求する（ASP3 にクラスが無いので出典側は裸で書いていた）。exinf を 0 にしてはいけない理由は C6 の同項目を参照（`sio_isr` が exinf を siopid として `siopcb_table[siopid-1]` に使う） |
| chip_kernel.h / chip_serial.c / chip_serial.h / chip_stddef.h / esp32c3.h / esp32c3_uart.c / esp32c3_uart.h / esp32c3_usbjtag.c / esp32c3_usbjtag.h / intmtx_kernel_impl.h（計10本） | **バイト同一**（`cmp` で確認済み） | — |
| （持ち込まない）chip_os_awareness.py | — | 本 repo に対応機構が無い（C6 と同じ扱い） |
