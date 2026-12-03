# Xtensa OS依存部の比較：FMP3自前ポート vs NuttX vs Zephyr

> ## 2026-07-22 訂正：**本書の中心的な結論は後に否定された**
>
> 本書 §「構造的な欠落は無い」（`:51`）は
> **「自前ポートの骨格は参照実装と等価で、構造的な欠落は無い」**と結論したが、
> **これは誤りだった**。実際には構造的な欠落が存在し、**実機フリーズの真因**と確定している：
>
> - **ZOL（Zero-Overhead Loop）レジスタ LBEG/LEND/LCOUNT の退避が、
>   `#if XCHAL_HAVE_LOOPS` が未定義だったため全ビルドで死コードだった。**
>   退避されない LCOUNT が残留し、無関係なコードがループ命令として暴走した。
>   経緯と一次証跡は `docs/status.md` の ZOL 節、および
>   `非公開作業記録/` の実機 JTAG 解析記録を参照。
>
> さらに本書 `:57` は
> 「自前ポートの例外フレームは PS/a0-a15/EPC1/SAR/EXCCAUSE/**LBEG/LEND/LCOUNT** のみ」と、
> **その死んでいたコードが保存するはずだったレジスタを「フレームに含まれる」と
> 事実として記載していた。** コードの存在を、機能の存在と読み違えた形である。
>
> ⇒ **本書の比較表は「ソースにその記述が在るか」を見ており、
> 「そのコードが実際に有効化されているか」を確かめていない。**
> 同種の比較を行うときは、`#if` で無効化されていないことまで確認すること
> （`gcc -E` で展開する、あるいは逆アセンブルして命令が実在することを見る）。
>
> **他にも現物と逆の記述がある**（2026-07-22 のドキュメントレビューで実測確認）：
> - `:33` / `:80-84` の「FPU 無し・CPENABLE 未管理」→ **eager 方式で実装済み**
>   （`TA_FPU` 属性、2026-07-10 ユーザー決定。`core_support.S` 等）
> - 行番号参照はほぼ全て陳腐化している（`fmp3/` 集約・`esp/` 改称のため）
>
> **本書は「2026-07-08 時点の調査記録」として読むこと。現状の設計判断には使わないこと。**
> 詳細は `非公開作業記録/20260722-design-doc-review/core-design.md`。
>
> なお本書の**方法論**（参照実装と系統的に突き合わせる）自体は有効であり、
> 割込み/CPUロックモデルの記述は現物と完全一致していることも同レビューで確認されている。

作成日：2026-07-08
目的：WiFiアイドル時フリーズ調査（`esp/debug/JTAG_DEBUG.md` 追記45）で残った
「Windowed ABIのレジスタウィンドウスピル/フィル×プリエンプションの相互作用」仮説の
検証の一環として、自前arch層（`arch/xtensa_gcc/`）の設計を、実績のある2つの
Xtensaポート（NuttX・Zephyr）と系統的に比較し、参照実装に有って自前ポートに無い
保護機構を洗い出す。

## 調査対象

| 実装 | ソース | バージョン |
|---|---|---|
| FMP3自前ポート | `arch/xtensa_gcc/common/`（core_support.S 等） | 本リポジトリ HEAD |
| Zephyr | `~/TOPPERS/ToZ/zephyr/arch/xtensa/` | v4.4.1 (1f6485eca25) |
| NuttX | apache/nuttx master（sparse clone、`arch/xtensa/`） | 2026-07-08時点 |
| （補助）ESP-IDF FreeRTOS | `~/tools/esp-idf/components/xtensa/` | blob本来の宿主として決定的箇所のみ |

## 総括表

| 項目 | FMP3自前ポート | NuttX | Zephyr |
|---|---|---|---|
| Window O/U例外ベクタ | **ROM常駐に依存**（VECBASE不変更、core_support.S:51） | 自前をVECBASEへ（xtensa_window_vector.S、esp32s3_start.c:515で`wsr vecbase`） | 自前をVECBASEへ（window_vectors.S、default.ld:320でVECBASE+0x0固定） |
| 割込みベクタ | ROM `_UserExceptionVector`(0x40000340)→xtos表経由で自前`_kernel_l1int_entry` | 自前（xtensa_int_handlers.S） | 自前（`DEF_EXCINT`、xtensa_asm2.inc.S:658-841） |
| 割込みフレーム | ROM規約256B（`EXC_FRAME_SIZE`）、中断タスクスタックSP-0x100 | `XCPTCONTEXT_SIZE`、SP下（xtensa_macros.S:200） | BSA（16Bアライン）、SP下（inc.S:727） |
| エントリ時の窓スピル | **毎回全窓**（ROM `xthal_window_spill_nw`、core_support.S:327） | **毎回全窓**（`SPILL_ALL_WINDOWS`＝rotw+ダミー書込で例外誘発、xtensa_asm_utils.h:51-73、xtensa_context.S:201） | **遅延**（`xtensa_save_high_regs`で高位regのみ、スレッド切替確定時のみ`SPILL_ALL_WINDOWS`、inc.S:588-600＝"zero cost interrupts"） |
| コンテキスト保存先 | TCBにSP+PCのみ、レジスタ本体はスタック上フレーム | TCB `xcp.regs`に全レジスタコピー（irq.h:217） | スタック上BSA、`switch_handle`=SP（thread.c:121） |
| 復帰方式 | `retw`フィル任せ+`rfe`、**毎回WINDOWBASE=0/WINDOWSTART=1へ正規化しdispatcher_1経由の統一復帰**（core_support.S:398-411） | `rfe`/`rfi N`+遅延フィル、正規化なし | `rfi`+遅延フィル、正規化なし（全スピル後は自然に単一ビット、xtensa_asm2_util.S:19-21） |
| ISR実行条件 | **INTLEVEL=0 + INTENABLE=0**（全割込みマスク、core_support.S:302-310） | INTLEVEL=EXCM_LEVEL(3)（xtensa_macros.S:104-113） | 本来のINTLEVEL復元（ネスト許容）、L1は最低INTLEVEL=1（inc.S:515-536） |
| ネスト割込み | 不可（検出でpanicループ、core_support.S:463） | 不可（DEBUGASSERT、xtensa_irqdispatch.c:62） | **可**（nestedカウンタ、inc.S:550-578） |
| CPUロック | `rsil 15`（core_kernel_impl.h:201） | `rsil 3`（irq.h:294-313） | `rsil 3`＝EXCM_LEVEL（irq.h:259-266） |
| SCOMPARE1/THREADPTR/BR/MAC16退避 | **無し** | SCOMPARE1/THREADPTR保存（xtensa_context.S:115-154） | 条件付き保存（xtensa_asm2_context.h） |
| コプロセッサ(FPU) | **無し**（CPENABLE未管理） | eager（毎切替save/restore、CPENABLE込み。lazyは`#error`未実装、CP-disabled例外はPANIC、xtensa_user_handler.S:354-381） | FPUはeager（FPU_REG_SAVE、inc.S:99-153）、HiFiはlazy(CPENABLE)選択可（vector_handlers.c:585-634） |
| alloca(movsp)例外 | ROM任せ | 自前`_xtensa_alloca_handler`（xtensa_window_vector.S:142-159） | 自前`_xt_alloca_exc`（window_vectors.S:96-115） |
| タスクスタックの割込み用ヘッドルーム | 加算なし（シムは8KB固定プール、esp_shim_cfg.h:15） | 加算なし（実行時にSP下へ確保、xtensa_createstack.cにガード無し） | 加算なし（同様。USERSPACE特権スタックのみ例外） |
| 割込みスタック切替 | 全窓スピル後に`load_my_istkpt`＋擬似call4（core_support.S:330-352） | `setintstack`マクロ（SP範囲チェックで多重切替回避、xtensa_macros.S:47-72） | `CROSS_STACK_CALL`（ファントムフレーム2つ、inc.S:267-414） |

## 設計方針の位置づけ

- **自前ポートはNuttX型（毎回全スピル）に近く、さらに保守的**。独自な点は
  (1) ROMベクタ／ROMスピルルーチンへの全面依存、
  (2) 割込み出口で毎回ウィンドウ状態を正規化（WINDOWBASE=0/WINDOWSTART=1）して
  dispatcherの単一経路に合流させる統一復帰、の2つ。性能は3者中最も悪いが、
  ウィンドウ状態機械は最も単純（割込みを跨いだライブウィンドウが存在しない）。
- **Zephyrだけが遅延スピル**。割込みで中断されたタスクの窓はCROSS_STACK_CALLの
  「ファントムフレーム2つ」（中断時SPと割込みスタック先頭を偽装フレームに置く）で
  ISR側の関数呼出しに伴う自然なWindow Overflowに任せ、復帰スレッドが変わる時だけ
  全スピルする。
- 3者共通の骨格：最初の割込みフレームは中断タスクスタックのSP直下／nested 0→1で
  専用割込みスタックへ切替／クリティカルセクションはPS.INTLEVELベース。
  **自前ポートの骨格は参照実装と等価で、構造的な欠落は無い。**

## 実質的なギャップ（バイナリ実測で裏取り済み）

### 1. 特殊レジスタ（SCOMPARE1/THREADPTR/BR/MAC16/FPU）を一切退避しない

自前ポートの例外フレームはPS/a0-a15/EPC1/SAR/EXCCAUSE/LBEG/LEND/LCOUNTのみ。
ESP-IDF FreeRTOSは割込みエントリ毎に`xchal_ncp_store`（tie-asm.h）で
THREADPTR/BR/SCOMPARE1/MAC16(M0-M3,ACCLO/ACCHI)を`XT_STK_EXTRA`領域へ退避しており
（xtensa_context.S:162,265）、blobはこの環境を前提にビルドされている。
NuttXはSCOMPARE1/THREADPTRを、Zephyrは構成に応じて同等物を退避する。

**実測（2026-07-08、xtensa-esp32s3-elf-objdumpによる全数走査）**：

- 全blob（libpp/libnet80211/libcore/libcoexist/libmesh/libphy）：
  FPU命令・MAC16・THREADPTRアクセス・`s32c1i` すべて **0件**。
- 自ビルド`build/wifi_xip/fmp_xip.elf`・`sram.elf`：FPU命令・THREADPTR **0件**。
  `s32c1i`はカーネルのジャイアントロック`core_cas`
  （chip_kernel_impl.h:83-91、loc_spn/wup_tsk等にインライン展開）のみで、
  これらはすべてlock_cpu（INTLEVEL=15）下でしか実行されないため、
  SCOMPARE1がプリエンプションを跨いで生存する必要が無い。
  （`wpa_parse_wpa_ie`内に見えた`s32c1i`は逆アセンブラのデータ誤解釈＝偽陽性と確認）

→ **現行バイナリでは発火し得ないが、タスクコンテキスト（INTLEVEL=0）で
`__atomic`系ビルトインや浮動小数点を使うコードが入った瞬間に無音で壊れる地雷**。
`wsr scompare1`→`s32c1i`の2命令間で割込み→カーネルサービス（同じくSCOMPARE1を
使用）→復帰、というシーケンスでCAS結果が破損する。将来Wi-Fi以外のミドルウェアを
載せる際は、フレームへのNCP退避追加（ESP-IDF方式）を要検討。

### 2. CPENABLE未管理

NuttXはCP-disabled例外を明示的にPANIC（設計判断の文書化）、初期有効セットを
`CONFIG_XTENSA_CP_INITSET`で管理。ZephyrはFPUをeager保存。自前ポートはROM初期値
任せで、FPU使用時の挙動（例外か無音破壊か）が未定義。FPU未使用の現状は実害なし。

### 3. ROM依存の代償

NuttX/Zephyrが自前ベクタを持つ最大の理由は、ROM内部仕様（256Bフレーム規約、
`[a1-12]`から呼出し元SPを辿るスピル動作等）への依存を断つこと。自前ポートが実機で
踏んだ`_start`の`[a1-12]`未初期化スピル破綻（start.S:96-108のコメント参照）は
この結合の症状。機能等価だが、文書化の弱いROM契約に乗っている点は留意。

## WiFiアイドル時フリーズ調査（追記45仮説）への含意

「Windowed ABIスピル/フィル×プリエンプション」の扱いにおいて、参照実装に有って
自前ポートに無い保護は上記1・2のみで、**いずれも現行バイナリでは発火し得ない**
（使用命令が存在しないため）。窓例外・スピル・復帰の骨格自体は3者等価か、
自前ポートの方がむしろ保守的（毎回全スピル＋正規化）である。

したがって本比較は、`wDev_IndicateFrame`のmemcpy宛先破壊（追記42）を直接説明する
arch層差分を**発見できなかった**という結果であり、「arch層の構造欠陥」説をさらに
弱める。残る実験候補として「ROMウィンドウハンドラ＋`xthal_window_spill_nw`を
NuttX/Zephyr式の自前実装へ差し替えて挙動比較」はあり得るが、両者ともCadence標準
コードの移植であり差が出る見込みは低い。

→ Codex提案（真因追及を打ち切り、watchdog/カナリア機構による検知・証跡保存・
安全な再起動、およびリンカによるカーネルデータ隔離へ主工数を移す）を後押しする
材料と位置づける。
