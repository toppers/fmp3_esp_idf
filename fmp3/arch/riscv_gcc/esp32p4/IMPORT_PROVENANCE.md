# `arch/riscv_gcc/esp32p4/`（P4 chip 依存部）の出典と乖離

本ディレクトリは **`fmp3_core`（submodule）の同名ディレクトリ
`fmp3/fmp3_core/arch/riscv_gcc/esp32p4/` の複製**である（統合計画 判断点 B-2・段1・2026-08-14）。
複製にした理由と、その代償（同じものがツリーに 2 部ある）については
`cmake/a1_p4_chip_pristine_audit.sh` の冒頭コメントを参照。

- 出典ツリー: `fmp3/fmp3_core`（submodule。上流は TOPPERS/FMP3 svn 3.4）
- 検査するのは `cmake/a1_p4_chip_pristine_audit.sh`（configure 時 fail-closed）
- **既定は「pristine とバイト同一」**。乖離させるには本表 §2 への申告が要る。

---

## 1. 監査の掛かり方（読む前に）

`a1_p4_chip_pristine_audit.sh` は 3 つを見る。

1. pristine の全ファイルが複製側に**在る**か（欠落を検出）
2. 複製側にだけ在るファイルが**申告済み**か（`CMakeLists` 側の ADDED リスト。
   現在 `chip.cmake` / `chip_kernel.py` / `clic_kernel.py` の 3 本）
3. 内容が**バイト同一**か。**同一でない場合は本表 §2 の申告と照合する**（2026-08-16 追加）

§2 の照合は **2 つの sha256 を両方**要求する。

- **乖離前 sha256** … `fmp3_core` 側の現物と一致すること。
  ⇒ **上流 pin が動いたら止まる**。「上流が同じ場所を直したのに複製が古いまま」
  という壊れ方を、エラーにならないまま素通りさせない。
- **乖離後 sha256** … 複製側の現物と一致すること。
  ⇒ **申告した以上の改変をしたら止まる**。

申告に無い乖離は従来どおり rc=1 で止まる。

**なぜ svn 作業コピーと直接比べないか**: svn はこの機械にしか無い。
それを前提にすると他の機械では「対象なし＝成功」に化ける（always-pass）。
`target/m5stamp_esp32p4_gcc/IMPORT_PROVENANCE.md` と同じ判断である。

---

## 2. 意図的な乖離（申告つき）

**（2026-08-16 解消）** 下表の D1/D3 は同日中に **fmp3_core（fork）本体へ取り込まれ**
（branch `fix/p4-clic-ipm`・commit `685b36a`）、本 repo の submodule pin を同コミットへ
更新したことで**乖離は解消した**（複製は再び pristine とバイト同一。監査は通常経路で
PASS する）。コメント文面は fmp3_core へ持ち込むにあたり repo ローカル参照
（非公開作業記録）を除いた自己完結形へ正準化してある。svn 作業コピー
`~/TOPPERS/fmp3_3.4` へも同一内容を適用済み（svn commit はユーザー実施待ち）。
下表は**履歴として保持**する（乖離が存在した期間: dev repo 側 2026-08-16 の
数時間・該当 golden 1 世代）。


| ファイル | pristine の sha256（乖離前） | 現在の sha256（乖離後） | 乖離の内容・時期・理由 |
|---|---|---|---|
| `chip_support.S` | `458ab2422b2294487686714682ce10a211e8980c77422cfbe25e06db21f6794d` | `d44811fe8be822247a44f6210581584f148fe46d998a0c949524cfd90ad1320e` | **D3（2026-08-16）**: `irc_get_intpri` に `srli a1, a1, 5` を追加（＋理由のコメント）。内部表現（CTL バイト）のレベルは上位 3 ビットにあるので、外部表現へ戻すには `>>5` が要る（`EXT_IPM(pri) = -(pri>>5)` と同形）。実機で IPM=-1 のとき **-32**（D1 前）/ **-63**（D1 後）を返すことを実測。さらに **D1 を入れると `TIPM_ENAALL` でも内部表現が 0x1f になるため -31 を返し、`exc_sense_intmask()` が「全解除」を認識できなくなる**（＝D1 が D3 を潜在から現行へ引き上げる）。ゆえに D1 と D3 は**セットで入れる必要がある**。実測は `非公開作業記録/20260816-p4-clic-fixes/RESULT.md`（M7 / M7-ctl）。**上流へ報告する** |
| `chip_kernel_impl.h` | `0297e24f9e6c432421350fe303cce76bcdb488ad27e2988dce922abd8a144526` | `39165f23c17ed1c4b65e480ebf2bf6e5b493557a648398a79cfc1d53ae4c78dd` | **D1（2026-08-16）**: `INT_IPM(ipm)` に `\| 0x1FU` を追加（＋理由のコメント）。CLIC の線側優先度バイトは下位 5 ビットがハード強制 1、閾値レジスタは書いた値をそのまま保持——**この非対称**のため、同じ `(-ipm)<<5` を両方へ書くと閾値と同じレベルの割込みだけがマスクされない（`chg_ipm(-1)` がレベル 1 を止められず `test_ipmmask` が FAIL）。ESP-IDF の閾値符号化（`components/riscv/include/esp_private/interrupt_clic.h:76-83` の `NLBITS_TO_BYTE`）と同形にする修正。実機 9 通りの実測・修正前後の A/B は `非公開作業記録/20260816-p4-clic-fixes/RESULT.md`。**上流（svn fmp3_3.4）へ報告する**（文案 `非公開作業記録/20260816-p4-clic-fixes/UPSTREAM-REPORT-DRAFT.md`） |

---

## 3. 複製側にだけ在るファイル（監査は存在のみ・内容は見ない）

これらは `cmake/a1_p4_stage1.cmake` の `A1_P4_CHIP_ADDED` が正本
（本表は読み手のための写しであり、監査はこの表を見ない）。

| ファイル | 何か |
|---|---|
| `chip.cmake` | svn `Makefile.chip` の CMake 版（段1。本 repo の正準ビルドは CMake） |
| `clic_kernel.py` | `fmp3_core/arch/riscv_gcc/common/clic_kernel.trb` の cfg_py 版。置き場所の理由は当該ファイル冒頭のコメント（`common/` は pristine なので置けない） |

**（2026-09-18）`chip_kernel.py` はこの表から外した。** 段1 で書いたときは上流に
無かったが、`fmp3_core` の `main` が同じ変換（`chip_kernel.trb` の cfg_py 版）を
持つようになり、submodule pin を `main` のマージ結果（`9d391af`）へ移した時点で
**両側に在る**ファイルになった。差はヘッダコメント 9 行だけだったので、**複製を
pristine と同一にして乖離を 0 にした**（§2 へ申告を足すのではなく、乖離そのものを
無くす方を採った）。生成物が変わらないことは推測ではなく実測で確かめてある——
複製を pristine に差し替えて `seam-p4-smp` を建て直し、`app_xip.bin` の sha256 が
golden `01806bdd841c…` と**バイト一致**した。

---

## 4. 未修正のまま残した既知の欠陥（**乖離ではない**・記録のみ）

修正すると本表 §2 の行が増えるが、**実害を実証できなかったので直していない**もの。
上流報告には含める。

- **D2 `chip_support.S:135-142`**: 内部割込み（msi=線3・mti=線7）の入口で
  `li a3, 1`（＝閾値バイト 0x01＝レベル 0）を設定している。線自身はレベル 7
  （`chip_kernel_impl.c:185-210` が CTL=0xE0 を書く）なので、**閾値としては不整合**。
  ところが実機で測ると、tick(mti) ハンドラ実行中の `mintstatus.mil` は **0xFF**
  であり、ハードの in-service level が全レベルを止めている。そのためレベル 1 の
  外部割込みを保留させても**横取りは起きなかった**（`非公開作業記録/20260816-p4-clic-fixes/`
  の M6。positive control つき）。⇒ **現時点の P4 では潜在バグ**。
  ただし `irc_end_int` のコメントが「本移植は割込み優先度マスクを threshold で行う
  ため mil=0 にしても threshold が保護を担う」と書いているのに、**内部割込みの
  threshold だけがその役を果たせない値になっている**という設計上の食い違いは残る。
- **D4 `fmp3_core/arch/riscv_gcc/common/clic_kernel_impl.c:55`**: 初期化で閾値へ
  生の `0` を書いている（`INT_IPM(TIPM_ENAALL)` を使っていない）。`0x00` も `0x1F` も
  「全通過」なので**実害なし＝様式の問題**。**共通部（`common/`）なので本表の管轄外**。
