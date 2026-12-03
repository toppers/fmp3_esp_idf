# TOPPERS/FMP3 の ESP32-S3 移植 設計メモ

ESP32-S3（Xtensa LX7 デュアルコア）へ TOPPERS/FMP3（SMPカーネル）を移植した際の
設計判断・実装構造・ハマりどころを集約する。P4/C6（RISC-V）移植で得た資産
（WiFi OSAシム、lwIP統合）を流用しつつ、S3固有の新規実装（Xtensaアーキテクチャ層）に
工数を集中した。実装状況の速報は `status.md`、割込み・WiFi系のデバッグ経緯は
`../esp/debug/JTAG_DEBUG.md` を参照。

---

## 0. 全体像

```
┌───────────────────────────── アプリ層 ─────────────────────────────┐
│  wifi_sta / bt_smoke / sample1 …  （CLASS でコア割付を指定）          │
├──────────────── ネットワーク / WiFi OSAシム ─────────────────────────┤
│  lwIP(NO_SYS=0) ── esp_shim(OSA) ── esp_wifi_adapter(osi_funcs)        │
│  wpa_supplicant / mbedtls / WiFi・PHY・coex バイナリblob               │
├───────────────────── FMP3 カーネル（機種非依存部） ──────────────────┤
│  task / dataqueue / semaphore / eventflag / mutex / time_event …      │
├──── arch: xtensa_gcc/common ──┬──── chip: xtensa_gcc/esp32s3 ─────────┤
│  レジスタウィンドウ例外        │  INTMTX・IPI・S32C1Iジャイアントロック  │
│  コンテキストスイッチ・割込み  │  シリアル(UART)                        │
├──────────────────── target: esp32s3_devkitc_gcc ────────────────────┤
│  systimer tick・リンカスクリプト・CLASS定義・ブート                    │
└─────────────────────────────────────────────────────────────────────┘
```

移植の三層構造は FMP3 の標準（arch＝プロセッサ共通、chip＝チップ固有、target＝ボード固有）に
従う。`xtensa_gcc/common` は Xtensa 汎用、`xtensa_gcc/esp32s3` は S3 固有（INTMTX/IPI/glock）、
`target/esp32s3_devkitc_gcc` は DevKitC-1 固有（tick/UART/メモリ配置）。

---

## 1. ABI選択：Windowed ABI（必須）

- **Windowed ABI を採用する**。理由は WiFi/BT のバイナリblob（`libpp.a`/`libnet80211.a`/
  `libbtdm_app.a` 等）が windowed ABI でビルドされており、Call0 ABI とはリンクできないため。
- Windowed ABI では関数呼び出しでレジスタウィンドウが回転し、物理レジスタが不足すると
  **Window Overflow/Underflow 例外**が発生する。この例外ハンドラの実装が arch 層の要。
  - `arch/xtensa_gcc/common/core_support.S` に Overflow/Underflow ハンドラを実装。
  - コンパイルフラグは全ソース共通で **`-mlongcalls`**（遠方呼び出しでもリンク可能に）。
- 落とし穴：`unlock_cpu()` を `wsr.ps 0`（PS全体クリア）で実装すると **PS.WOE（Window
  Overflow Enable, bit18）** まで 0 になり、以後の深い呼び出しで Window Overflow が
  検出されず**レジスタウィンドウが黙って壊れる**。→ INTLEVEL のみ書き換える `rsil` を使う
  （`core_kernel_impl.h` の unlock_cpu 参照）。tick ハンドラの呼び出し深さで顕在化した実績あり。

---

## 2. コンテキストスイッチ・例外/割込みベクタ

- コンテキストスイッチは `core_support.S` に実装。レジスタウィンドウを持つため、切替時に
  **ライブなウィンドウをスタックへスピル**してから切り替える（`spill_windows` 相当）。
- 例外/割込みは Xtensa のベクタテーブル（`start.S` で配置）から入る。割込みは
  `_kernel_l1int_entry`（`core_support.S`）→ `_kernel_l1int_dispatch`（`target_timer.c`）で
  ディスパッチ。**割込み処理は非タスク用の割込みスタック（istack）へ切替えて実行**する
  （`_kernel_istack_prc1/prc2`、コア毎に既定4KB＝`DEFAULT_ISTKSZ`）。
- 割込み出口では p_runtsk/p_schedtsk を直接比較する**遅延ディスパッチ**を行う（別途
  「ディスパッチ保留」フラグは立てない。設計は steering の interrupt-preemption メモ）。
- コプロセッサ（FPU等）：CPENABLE レジスタによる lazy save 方式が一般的。TCB拡張が必要
  - **2026-07-22 訂正**：本ポートは **lazy を採用しなかった**（2026-07-10 ユーザー決定）。
    **eager 方式**（`TA_FPU` 属性のタスクは毎回保存/復元）で**実装・実機検証済み**。
    lazy は SMP でコア間の所有者移動が絡み複雑になるため。TCB 拡張が要る点は同じ。
    正本は `docs/functional-design.md`（FPU 節）と `CLAUDE.md` フェーズ3。
  （現状のブリングアップ範囲では未使用のため最小実装）。

---

## 3. 割込みモデル

### 3-1. Xtensa割込みレベルとカーネル管理範囲
- Xtensa の割込みは**レベル1〜7**（+ NMI）。ESP32-S3 は割込みマトリクス（INTMTX）で
  ペリフェラル割込みソースを各コアの CPU 割込み線へルーティングする。
- **CPUロックは全割込みマスク方式**：`lock_cpu()` = `rsil 15`（PS.INTLEVEL を15へ＝全レベル
  マスク）、`unlock_cpu()` = `rsil 0`。段階的な優先度マスク（BASEPRI相当）は使わない。
- カーネル管理割込みの優先度範囲は **`TMAX_INTPRI = -1`（最低優先＝レベル1）〜
  `TMIN_INTPRI = -3`（最高優先＝レベル3、XCHAL_EXCM_LEVEL=3）**。管理割込みは
  `lock_cpu`(rsil 15) で確実にマスクされるため、そのハンドラからサービスコールを
  呼べる。

### 3-2. 主な割込み線
| 用途 | CPU割込み | レベル | 備考 |
|---|---|---|---|
| カーネルtick | INT6（CCOMPARE0 or systimer） | 1 | `XT_TIMER_INTLEVEL=1` |
| IPI（コア間） | INT13 | 1 | `INTPRI_IPI = TMAX_INTPRI-1` |
| WiFi/coex | INTMTX 経由で INT0〜3 | (INTMTX優先度2) | `esp_shim.cfg` の CFG_INT(0..3) |
| ソフト割込みテスト | INT7 | 1 | 割込み管理API検証用 |

- WiFi 割込みは `esp_wifi_adapter.c` の `set_intr_wrapper` が INTMTX のルーティングと
  マトリクス優先度（内部表現2）を直接設定する。ハンドラは共通入口 `esp_shim_inthdr_N`
  → `shim_int_dispatch` → blob の ISR。
- 落とし穴：blob の `_ints_on` は INTMTX 側の ENABLE レジスタしか触らず **Xtensa の
  INTENABLE ビットを立てない**。CFG_INT した線を `ena_int()` で別途許可しないと WiFi
  割込みが発火しない（実機で int_count=0 を確認）。→ `set_isr_wrapper` でハンドラ登録時に
  `ena_int()` する。

---

## 4. SMP（デュアルコア）

### 4-1. タスクのコア割付（CLASS）
FMP3 の CLASS 機構でタスク／同期オブジェクトのコア割付を指定する。

| CLASS | 意味 |
|---|---|
| `CLS_PRC1` | 割付可能：PRC1(コア0)のみ／初期：PRC1 ＝**コア0固定** |
| `CLS_ALL_PRC1` | 割付可能：全コア／初期：PRC1 ＝**コア間マイグレーション可** |
| `CLS_PRC2` | 割付可能：PRC2(コア1)のみ ＝**コア1固定** |

- **設計指針（重要）**：WiFi/lwIP/OSAシムは全て **`CLS_PRC1`（コア0固定）**にする。
  シムのクリティカルセクションはローカルコアの割込み禁止（`rsil 15`）のみで**クロスコア
  ロックを持たない**（シングルコア前提の設計）。migratable にすると tcpip_thread と
  WiFiタスクが別コアで走り WiFi 共有構造を無排他で競合破壊する。ESP-IDF の
  「WiFi=PRO_CPU固定」と同じモデルに揃える（`../esp/debug/JTAG_DEBUG.md` 追記30）。

### 4-2. ジャイアントロック（glock）
- カーネル機種非依存部の共有データはジャイアントロックで保護。実装は S3 の
  **`S32C1I` 命令によるソフトスピンロック**（`chip_kernel_impl.h`）。
- **要注意**：S32C1I のクロスコア・アトミック性は **`ATOMCTL` レジスタの設定に依存**
  するが、本移植では ATOMCTL を明示設定しておらず「ROMが設定済み」の前提に留まる。
  内蔵RAMが internal operation モードだと S32C1I が自コア内のみアトミック＝コア間排他が
  成立しない恐れ。
  - **2026-07-22 訂正：下の是正案「ESP-IDF 同等（RCWモード）に設定」は実行できない。**
    **ESP-IDF 自身が ATOMCTL を明示設定していない**（実測：`esp-idf/components/` 全体で
    `wsr` による ATOMCTL 書込みは **0 件**。定義と退避構造体があるだけ）。
    したがって「ESP-IDF 同等にする」という指示は空を指している。
    コード側のコメントも既に現実に合わせて
    **「ATOMCTL(SR#99) は ROM が内蔵RAMの S32C1I を許可する値に初期化済みの前提
    （**ESP-IDF も明示設定しない**）」**（`fmp3/arch/xtensa_gcc/esp32s3/chip_kernel_impl.h:73-75`）
    と書き換わっている。
  - ⇒ 残る課題は「ATOMCTL を設定すること」ではなく、**ROM の初期値が実際にクロスコアで
    S32C1I を成立させているかを実測で確かめること**（クロスコア・ストレステスト）。
    なお SMP 構成（`seam-s3-smp` / `seam-lx6-smp`）は QEMU・実機とも稼働実績があり、
    ジャイアントロックが機能しない兆候は現時点で観測されていない（＝**潜在課題**であって
    現行バグではない）。
  ~~SMP を本格運用する前に `start.S` で ATOMCTL を ESP-IDF 同等（RCWモード）に設定し~~

### 4-3. コア間割込み（IPI）
- `chip_ipi.c` にコア間メールボックス割込みでIPIを実装（INT13、レベル1）。P4/C6 の
  RISC-V IPI を抽象化層へ Xtensa 版として追加。強制ディスパッチ・マイグレーション要求に使う。

---

## 5. ブート・XIP

- ブートは `start.S` → キャッシュ初期化（`flash_cache_init`）→ カーネル起動。
- **XIP（Execute In Place）方式**：3分割イメージをフラッシュへ書き込む。
  - `sram.bin @0x0`（起動コード `.iram_boot`＝start.S + flash_cache_init、および `.data`/`.bss`）
  - `rodata.bin @0x10000`
  - `text.bin @0x100000`（フラッシュ上で実行、キャッシュ経由）
- リンカスクリプトは `target/esp32s3_devkitc_gcc/esp32s3_xip.ld`。`.data`/`.bss` は DRAM、
  `.text`/`.rodata` はフラッシュXIP領域へ配置。
- ビルドは cmake ではなく **`configure.rb` + make + XIP relink**（`esp/boot/build_wifi_xip.sh`）。
  blob を `--start-group … --end-group` でリンクし、ROM ld（`esp32s3.rom.*.ld`）と
  ペリフェラル ld（`esp32s3.peripherals.ld`＝SENS等のレジスタ基底）を併用する。
  2026-07-17追記(F-10)：`build_wifi_xip.sh` はDirect Boot XIP方式であり、
  2026-07-16付けで**deprecated化**済み（`[DEPRECATED]`ヘッダ＋実行時警告あり）。
  標準は`esp/boot/build_seam_s3_*.sh`（seam方式、実ESP-IDF 2nd-stage bootloader
  経由）。3分割イメージ/XIP relinkの技術的な仕組み自体はseam版にも一部踏襲される
  （`build_seam_s3_wifi_espidf3_esp32s3.sh`等参照）が、本節が「現行手順」として
  `build_wifi_xip.sh`を挙げている点は更新が必要。詳細は`CLAUDE.md`「起動方式」節、
  `非公開作業記録/20260716-migration-defect-review/findings.md` F-9参照。

---

## 6. WiFi/BT 統合

### 6-1. OSA抽象化シム（esp_shim / esp_wifi_adapter）
- ESP-IDF の WiFi/BT blob は `wifi_osi_funcs_t`（`esp_wifi_os_adapter.h`）という OS 抽象化
  シム経由で動く。CPUアーキ非依存の設計で、C6/P4 のシム資産をベース流用。
- `esp_wifi_adapter.c` が osi_funcs テーブル（タスク生成・キュー・セマフォ・ミューテックス・
  タイマ・割込み制御）を FMP3 プリミティブへマップ。`esp_shim.c` がその実体
  （静的ヒープ、DTQプール、タスクプール等）。
- IDFバージョンごとに osi_funcs 構造体の ABI が変わるため、採用IDFバージョンを C6/P4 と
  揃える。BT は C3系コントローラ（`libbtdm_app.a`）を S3 でも使用。

### 6-2. lwIP
- `NO_SYS=0`・`LWIP_TCPIP_CORE_LOCKING=0`（メッセージパッシング）。tcpip_thread を
  `NET_TSK` に割当（`CLS_PRC1`）。設定は `esp/wifi/net/port/include/lwipopts.h`。

### 6-3. 動作範囲
- QEMU（Espressif フォーク）では arch 層検証とカーネルオブジェクト系サンプルまで。
  WiFi 無線は QEMU 非対応のため**実機必須**。
- 実機到達点：スキャン→WPA2→lwIP→DHCP→TCP/UDP/HTTP/HTTPS クライアント、
  デュアルコア動作（PRC_NUM=2）。BLE はコントローラ enable まで到達（emi.c:164 が残課題）。

---

## 7. 既知の課題・設計上の注意（ハマりどころ集）

1. **WiFi OSAシムはシングルコア前提**。クリティカルセクションが `rsil 15`（ローカルコアのみ）
   でクロスコアロック無し。→ WiFi/lwIP を `CLS_PRC1` に固定して回避（§4-1）。

2. **持続高レート送信時のヒープ断片化・自己ロック**。TXバッファを毎パケット動的malloc、
   かつシムキューがメッセージ毎malloc（ISR内malloc失敗で tx-done 取りこぼし）していた。
   → TXバッファ静的化（`tx_buf_type=0`）＋シムキューの固定プール化で解消。UDP送信で
   29.65Mbps 到達（`../esp/debug/JTAG_DEBUG.md` 追記30）。

3. **WiFiタスクのスタックがカーネルPCB(スケジューラ制御ブロック)を破壊**。JTAG実機解析
   （条件付きウォッチポイント）で確定。istack溢れ／SMPクロスコア／タイムアウト競合／
   unlock_cpu再入／arch層(ウィンドウスピル) の5仮説は実機で否定・撤回済み。真因は
   `ppTask`（WiFiドライバタスク）のスタックが本来のスロットを越えて`_kernel_pcb_prc1`
   （`p_runtsk`）へ張り出し、PHY較正/coex/ログ整形のスタック書込みが直接PCBを破壊、
   ディスパッチャがゴミSPをロードしTCBプール全体がゼロ化するカスケード。原因は
   `.bss`で LOGTASKスタック(既定1KB)/カーネルPCB/netif txbuf が隣接配置されるレイアウト。
   詳細・修正案は `../esp/debug/JTAG_DEBUG.md` 追記32。

4. **ATOMCTL 未設定**。S32C1I ジャイアントロックのクロスコア・アトミック性が未検証（§4-2）。

5. **起動バナーの文字化け**。両コア初期出力の干渉＋blob の ets_printf バイパス＋syslog
   バッファ／DRAM制約の複合。アプリ層では解決不可（`../esp/debug/JTAG_DEBUG.md` 追記27）。

6. **RNG等 C3アドレスの流用罠**。blob 移植時、C3 のレジスタアドレスをそのまま使うと
   S3 では別物で誤動作。実機レジスタ差分で発見した例が複数（BBPLL未設定、
   SENS_SARADC_CLK_EN 等）。

7. **【解決済み】HRTカウンタのラップ不整合＝WiFiアイドル時53.7秒フリーズの真因**。
   `target_hrt_get_current()`が生CCOUNT（32bit・80MHz）を80で割って返していたため、
   HRTCNTの実周期が 2^32/80MHz≈53.687秒 になる一方、`target_kernel.h` は
   RP2350由来のコピペコメント付き `#undef TCYC_HRTCNT`（ネイティブ2^32us周期前提）で
   カーネル`update_current_evttim()`のラップ補償を無効化しており、起動53.69秒で
   `current_evttim`が崩壊→既存の絶対期限タイムイベントが永遠に発火しない
   （タイマ駆動タスクの永眠＝アイドルフリーズ）。JTAG実機解析で機序確定
   （`../esp/debug/JTAG_DEBUG.md` 追記51）、CCOUNT生差分の64bit積算
   （per-core、SIL全割込みロック保護）への変更で解消・実機検証済み（同 追記52）。
   併せて判明した教訓：HRT読出しをRMW化する場合、`esp_shim_time_us()`等の
   **ロック無し呼出し経路との競合**で±2^32サイクル（≒53.7秒）の時刻飛びが起こる
   ため、関数内でのSILロック保護が必須（追記52の二次バグ）。

8. **【解決済み】GOT IP後の無音フリーズ／Core 1 LoadProhibited＝ZOL（ゼロオーバー
   ヘッドループ）コンテキスト未分離によるLCOUNT暴走掃射**。
   JTAG現行犯捕捉（追記53）で機序確定：LCOUNT=0xFFFFFFFF（ラップ由来、WiFiブロブが
   約1.2〜1.5回/秒の頻度で残置）を引き継いだままROM `memcpy`等のZOLループ内PCへ
   復帰すると、約43億回転のメモリ掃射に暴走し上位DRAM約170KBをRXデータで破壊
   （LoadProhibited/無音フリーズ/Guruダンプ欠落は踏み先の違いに過ぎない同一事象）。
   **真の構造欠陥**は`core_support.S`の`#if XCHAL_HAVE_LOOPS`ブロック（割込み/例外
   entry/exitでのLBEG/LEND/LCOUNT退避・復元）が**マクロ未定義で全ビルドで死コード**
   だったこと（トゥールチェーン汎用core-isa.hは`#include_next`委譲設計で、S3固有
   ヘッダに到達しない）。同マクロの自前定義（=1）による有効化＋`.Lret_do_restore`での
   LCOUNTサニティガード（閾値0xF0000000以上なら0へ置換・per-core診断カウンタ
   `_kernel_lcount_guard_cnt/val/pc`へ記録）で、実機ソーク6/6が240秒アイドルを完走
   （従来3/3フリーズの同条件）。ガードは毎回exactly 0xFFFFFFFFを捕捉し機序の直接証明が
   成立（`../esp/debug/JTAG_DEBUG.md` 追記54）。
   教訓：(a)gccのdoloop最適化はCのカウントループにもZOLを生成するため、ZOL退避/
   復元はWiFiブロブ専用ではなくカーネル全体の必須機能。(b)ガード閾値は「手書きasmの
   ループは小さい」前提が不成立（sample1のconsume_timeが正当に約6400万回転を使用）
   のため0xF0000000とした。(c)FMP3のsyslogは`%#x`未対応（0x%08xを使うこと）。

---

## 8. 参考

- 実装状況・テスト結果：`status.md`
- 割込み・WiFi・BT のデバッグ全記録：`../esp/debug/JTAG_DEBUG.md`
- 環境構築（QEMU/トゥールチェーン/openocd）：`environment-setup.md`
- リポジトリ構成：`repository-structure.md`
- 設計リファレンス：NuttX `arch/xtensa`、Zephyr `arch/xtensa`（レジスタウィンドウ例外・
  割込みエントリ）、ESP-IDF（WiFi/BT blob・osi_funcs・クロック/PHY較正シーケンス）
