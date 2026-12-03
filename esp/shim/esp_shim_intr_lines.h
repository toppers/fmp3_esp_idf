/*
 *  TOPPERS/FMP3 ESP32-S3 / ESP32(LX6) 移植 —
 *  ESP-IDF 割込み確保シムが使う CPU 割込み線の単一真実源
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

#ifndef ESP_SHIM_INTR_LINES_H
#define ESP_SHIM_INTR_LINES_H

/*
 *  ============================================================================
 *  なぜこのヘッダが在るか（2026-08-03・統合レビュー C-1 / T-2）
 *  ============================================================================
 *  `esp/shim/esp_shim_intr.c` の線表と、アプリ側 cfg の `CFG_INT`/`CRE_ISR` は
 *  同じ線番号でなければならない。両ファイルはその不変条件をコメントで
 *  明記していたが、実際に破れていた:
 *
 *    - `m5_factory_demo.cfg` は `a3d7cc0`（2026-08-02）で LX6 の
 *      `intno 8 is duplicated` を避けるためスロット1を 13 へ変更した。
 *      当時 factory は LX6 専用だったので、cfg をチップ無条件で
 *      4/13/9/12 にしても矛盾しなかった。
 *    - その後 `seam-s3-m5-factory`（S3）を同じ cfg のまま新設した。
 *      シム側は S3 で 4 / 8 / 9 / 12（スロット1は 8）を配線するので、
 *      S3-factory では
 *        * 線 8 … シムが配線し `ena_int(8)` するが cfg に登録が無い
 *        * 線 13 … cfg が ISR を登録するがシムは使わない
 *                  （しかも 13 = `XT_IPI_INTNUM`）
 *      という食い違いになっていた。
 *
 *  ⇒ 線番号をここ1箇所に置き、`.c` と `.cfg` の両方がこれを読む。
 *     ずれは「両方を直し忘れる」という形では構造的に起こせなくなる。
 *
 *  【cfg からこのヘッダを読めることの根拠（推測ではなく実測）】
 *  cfg_py/cfg.py の pass1 は `#include` を自分では解釈しない。
 *  ディレクティブをそのまま `cfg1_out.c` へ書き出し、静的APIの各引数を
 *  `const unsigned_t TOPPERS_cfg_valueof_intno_N = (unsigned_t)(<引数>);`
 *  として吐く（`fmp3_core/cfg_py/pass1.py`）。値はそれを C コンパイラで
 *  コンパイルして nm で読むので、引数にマクロを書いてよい。
 *  実在の前例: `chip_serial.cfg` の `CFG_INT(USART_INTNO, ...)`
 *  （実測: `build/seam_s3_ble/cfg1_out.c` に
 *   `TOPPERS_cfg_valueof_intno_17 = (unsigned_t)(USART_INTNO);` が在る）。
 *  `esp/shim` は cfg1_out のインクルード探索路に入っている（factory 2構成の
 *  `build.ninja` で実測）。
 *
 *  このヘッダを cfg 側でだけ include して `.c` 側で include し忘れる、
 *    という抜け道は残る。それを塞ぐため `.c` 側は `ESP_SHIM_INTR_NSLOT` も
 *    ここからしか得られないようにしてある（`.c` に定義を残していない）。
 *  ============================================================================
 *
 *  2026-08-08（LX6 SMP合成の前提作業）: NSLOT をチップ単位で変えた。
 *  ------------------------------------------------------------------------
 *  この割込み確保シムには実は2種類の利用者がいる:
 *    (a) GDMA（カメラ LCD_CAM・audio I2S）— S3限定。design.md
 *        `非公開作業記録/20260722-gdma-design/README.md`。同時に最大4本使う
 *        想定でNSLOT=4に決めた設計。
 *    (b) SD-over-SPI（`A1_M5_SDSPI=ON`。`m5/shim/m5_kernel_shim.c`の
 *        `esp_intr_alloc()`経由）— LX6の golden 構成
 *        （`seam-lx6-m5-factory`）が実際に使っている。
 *        `m5/drivers/m5_sdcard_idf.c`が`spi_bus_initialize()`を
 *        1回だけ呼ぶ（SD専用バス1本）ため、実測で必要なのは1本のみ
 *        （`esp-idf/components/esp_driver_spi/src/gpspi/spi_master.c`の
 *        `esp_intr_alloc()`呼び出しもホストあたり1回）。
 *
 *  LX6はGDMAを持たない（カメラ付きM5をサポートする計画も無いとユーザーが
 *  決定した。`非公開作業記録/20260807-p22-lx6-smp-research/RESULT.md`）ので、
 *  GDMA用の4本という見積もりをLX6にまで適用する根拠が無かった。
 *  それにもかかわらず旧版はチップに関係なくNSLOT=4を共有しており、
 *  LX6のスロット1を13番（`XT_IPI_INTNUM`と同じ）へ押し込まざるを
 *  得なかった——これがSMP化すると壊れる原因だった。
 *
 *  ⇒ LX6はSD-over-SPIが実際に使う1本だけを持つ（NSLOT=1・線4のみ）。
 *  この結果、LX6は13番を一切使わなくなり、IPIとの衝突が構造的に
 *  発生しなくなる（下の検査(B)で実測確認済み）。
 *
 *  2026-08-15（BL-H-9）: 上記の「LX6 の実要求は 1 本」は**数え落としだった**。
 *  ------------------------------------------------------------------------
 *  数えていたのは SD-over-SPI（SPI2/HSPI・`source=0x1e`）だけで、
 *  **`seam-lx6-m5-factory` では LCD（M5GFX の SPI3/VSPI・`source=0x1f`）が
 *  同じ確保口を先に通る**ことを見落としていた。ESP-IDF の SPI マスタ
 *  ドライバは**ホストあたり 1 本**確保するので、SPI ホストを 2 つ使う
 *  factory 構成の実要求は 2 本である。
 *
 *  実機で起きていたこと（Core Basic 実測・
 *  `非公開作業記録/20260814-ring-unification/RESULT.md` §21 と
 *  `非公開作業記録/20260815-blh9-lx6-intr-slots/logs/20-…-BEFORE-….log`）:
 *      [SPITR] -> esp_intr_alloc source=0x0000001f   ← LCD が唯一のスロットを取る
 *      [SPITR] -> esp_intr_alloc source=0x0000001e   ← SD
 *      [INTR]   er=0x00000101                        ← ESP_ERR_NO_MEM
 *      [SDIDF] VERDICT sdspidev=FAIL
 *  ⇒ LX6 の golden 構成である factory の SD が**丸ごと立たない**
 *    （`bc05f14` は「実機での LX6 factory 動作確認は行っていない」と
 *      自ら書いており、1 コアの golden 構成が実機未確認のままだった）。
 *
 *  ⇒ **LX6 は NSLOT=2（線 4 と線 9）**にする。13番を使わない点は変えない
 *    ので、BL-H-1 が獲得した「IPI と構造的に衝突しない」は保たれる
 *    （検査(B) は NSLOT>=2 の分岐がそのまま線9 を見る）。
 *
 *  【線9 を選んだ理由 — LX6 の空き線は 9 と 12 の 2 本しか無い】
 *  LX6 で `EXTERN_LEVEL` かつレベル1 の線は
 *    0,1,2,3,4,5,8,9,12,13,17,18
 *  （`esp-idf/components/xtensa/esp32/include/xtensa/config/core-isa.h:373-442`。
 *    6=TIMER・7=SOFTWARE・10=EDGE・11=PROFILING は除く）。
 *  factory 構成での使用中:
 *    0-3 = Wi-Fi/BT blob（`esp_shim.cfg`）  4 = 本ヘッダの LINE0
 *    5,7,8 = LX6 の BT blob 動的枠（同上）  6 = tick   13 = IPI
 *    18 = UART0 コンソール（`target_serial.h`・非USJ の LX6 既定）
 *    17 = Arduino T3 の GPIO 線（`arduino/core/arduino_interrupt.c`）
 *    23,27 = BT Level3（`esp_shim.cfg`・チップ無条件）
 *  ⇒ 残るのは 9 と 12 だけ。**9 を採る**（S3 の LINE2 と同値になり、LX6 の
 *    線集合 {4,9} が S3 の {4,8,9,12} の部分集合になる）。
 *  **正直に書く残リスク**: 9 は blob が動的に選ぶ範囲（1〜15。
 *    `esp_shim_cfg.h`）の内側である。ただし**現行の LINE0＝線4 も同じ
 *    範囲の内側**で成立しており、LX6 blob が実機で選ぶと確認済みなのは
 *    5/7/8 のみ（`非公開作業記録/20260714-esp32-classic-wifi-bt/steering.md`）。
 *    範囲外（16以上）のレベル1 EXTERN_LEVEL 線は 17/18 しか無く両方
 *    埋まっているので、「範囲外へ逃がす」選択肢は物理的に存在しない。
 */

/*
 *  参照する側の定義（線の衝突検査に使う）。
 *   - `XT_IPI_INTNUM`   … IPI が使う線（`fmp3/arch/xtensa_gcc/<chip>/chip_ipi.h`）
 *   - `XT_TIMER_INTNUM` … tick が使う線（`fmp3/target/<board>/target_timer.h`）
 *  どちらも `CFG_INT` を通らず `_kernel_inh_handler_tbl[]` に登録されない
 *  ので、cfg の重複検査（`intno N is duplicated`）では検出できない。
 *  ⇒ 検出はここでやるしかない。
 *
 *   - `USART_INTNO`     … コンソールが使う線（`fmp3/target/<board>/target_serial.h`）
 *  2026-08-15（BL-H-9）に追加。**こちらは cfg 側では捕まる**
 *  （`chip_serial.cfg` が `CFG_INT(USART_INTNO,…)` を出すので、重なれば
 *   `intno N is duplicated` になる）が、**捕まるのは cfg を通る構成だけ**で、
 *  しかもエラー文は「どの線が誰と重なったか」を言わない。本作業で線を選ぶとき
 *  実際に 17/18（＝コンソールと Arduino T3）が候補に挙がったので、
 *  **選定の前提をビルド時の機械照合として残す**（検査(D)）。
 */
#include "chip_ipi.h"
#include "target_timer.h"
#include "target_serial.h"

/*
 *  スロット数と各スロットの CPU 割込み線（チップ単位）。
 *
 *  【共通の前提（`esp_shim_intr.c` 冒頭の実測に基づく）】
 *  本ポートの `INTNO` は Xtensa の CPU 割込み線番号(0〜31)。
 *  `XCHAL_INT*_TYPE` が `EXTERN_LEVEL` かつレベル1の線は
 *    0,1,2,3,4,5,8,9,12,13,17,18
 *  使用中: 6=tick / 7=SW / 13=IPI / 5 または 17=コンソール /
 *          0-3=Wi-Fi/BT blob 用(`esp/shim/esp_shim.cfg`) / 23,27=BT Level3
 *
 *  【S3: GDMA用に4本】
 *  m5 単体では 0〜3 も空くが、将来 wifi/ble と統合したときに衝突しない
 *  よう安全側に寄せて 4/8/9/12 を使う。
 *
 *  【LX6: SPI ホスト 2 本ぶん（LCD=SPI3 と SD=SPI2）で 2 本】
 *  `esp_shim.cfg` の LX6 ブロックが線 5/7/8 を BT/Wi-Fi blob 用に既に使う
 *  （m5 系 cfg が `esp_shim.cfg` を INCLUDE するため、線8を使うと cfg が
 *  `intno 8 is duplicated` で落ちる。実測）。線4はS3スロット0と同じで
 *  blob・tick・console・IPI のいずれとも衝突しない。線9 は 2026-08-15
 *  （BL-H-9）に追加した2本目——選定理由は冒頭の当該節に書いた。
 */
#if defined(TOPPERS_ESP32_LX6)
#define ESP_SHIM_INTR_NSLOT		2
#define ESP_SHIM_INTR_LINE0		4
#define ESP_SHIM_INTR_LINE1		9
#else	/* ESP32-S3 */
#define ESP_SHIM_INTR_NSLOT		4
#define ESP_SHIM_INTR_LINE0		4
#define ESP_SHIM_INTR_LINE1		8
#define ESP_SHIM_INTR_LINE2		9
#define ESP_SHIM_INTR_LINE3		12
#endif

/*
 *  ============================================================================
 *  ビルド時の機械照合（チップで分岐しない。線の値そのものと NSLOT を見る）
 *  ============================================================================
 *  旧版（`esp_shim_intr.c` に在ったもの）は `#if defined(TOPPERS_ESP32_LX6)`
 *    の内側にしか無く、S3 が線13を使う場合を1件も捕まえられなかった
 *    （統合レビュー C-1）。⇒ 検査はチップで分岐しない。
 *  NSLOT がチップで異なるようになったので、LINE1..3 は「そのスロットが
 *    実在するときだけ」検査する（存在しないスロットのマクロは未定義のまま）。
 */

/*
 *  (0) 参照する定義が見えていること。
 *  見えていないと `#if X == Y` は 0==0＝真 や 0==13＝偽 に化けて、
 *    検査が素通りするか誤爆する（＝検査が存在しないのと同じ）。
 *    `#error` で先に落とす。
 */
#if !defined(XT_IPI_INTNUM)
#error "XT_IPI_INTNUM が見えていない（chip_ipi.h）。線の衝突検査が素通りする"
#endif
#if !defined(XT_TIMER_INTNUM)
#error "XT_TIMER_INTNUM が見えていない（target_timer.h）。線の衝突検査が素通りする"
#endif
#if !defined(TNUM_PRCID)
#error "TNUM_PRCID が見えていない（kernel.h/target_kernel.h）。SMP 検査が素通りする"
#endif
#if !defined(USART_INTNO)
#error "USART_INTNO が見えていない（target_serial.h）。コンソール線の衝突検査が素通りする"
#endif

/*
 *  (A) tick 線との衝突は常に禁止。
 *  tick(`XT_TIMER_INTNUM`) は `CFG_INT` を通らず `target_timer.c` が
 *  個別処理する（ハンドラ表に未登録）。単一プロセッサでも常時走っているので、
 *  ここに ISR を載せると「tick のたびにシムの ISR も走る」か、
 *  逆に cfg が tick 線を奪って tick が壊れる。
 */
#if (ESP_SHIM_INTR_LINE0 == XT_TIMER_INTNUM)
#error "esp_shim_intr: CPU割込み線が tick(XT_TIMER_INTNUM) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 2) && (ESP_SHIM_INTR_LINE1 == XT_TIMER_INTNUM)
#error "esp_shim_intr: CPU割込み線が tick(XT_TIMER_INTNUM) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 3) && (ESP_SHIM_INTR_LINE2 == XT_TIMER_INTNUM)
#error "esp_shim_intr: CPU割込み線が tick(XT_TIMER_INTNUM) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 4) && (ESP_SHIM_INTR_LINE3 == XT_TIMER_INTNUM)
#error "esp_shim_intr: CPU割込み線が tick(XT_TIMER_INTNUM) と衝突している。別の空き線へ移すこと"
#endif

/*
 *  (B) IPI 線との衝突は SMP(TNUM_PRCID>=2) で禁止。
 *  IPI(`XT_IPI_INTNUM`) も `CFG_INT` を通らないので cfg の重複検査では
 *  絶対に検出できない。単一プロセッサでは IPI 経路自体がコンパイルされない
 *  ので無害。
 */
#if TNUM_PRCID >= 2
#if (ESP_SHIM_INTR_LINE0 == XT_IPI_INTNUM)
#error "esp_shim_intr: SMP(TNUM_PRCID>=2)で CPU割込み線が IPI(XT_IPI_INTNUM) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 2) && (ESP_SHIM_INTR_LINE1 == XT_IPI_INTNUM)
#error "esp_shim_intr: SMP(TNUM_PRCID>=2)で CPU割込み線が IPI(XT_IPI_INTNUM) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 3) && (ESP_SHIM_INTR_LINE2 == XT_IPI_INTNUM)
#error "esp_shim_intr: SMP(TNUM_PRCID>=2)で CPU割込み線が IPI(XT_IPI_INTNUM) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 4) && (ESP_SHIM_INTR_LINE3 == XT_IPI_INTNUM)
#error "esp_shim_intr: SMP(TNUM_PRCID>=2)で CPU割込み線が IPI(XT_IPI_INTNUM) と衝突している。別の空き線へ移すこと"
#endif
#endif /* TNUM_PRCID >= 2 */

/*
 *  (D) コンソール線（`USART_INTNO`）との衝突は常に禁止（2026-08-15・BL-H-9）。
 *  重なると、シムが載せたペリフェラルの割込みが `sio_isr` と同じ線を叩くか、
 *  逆にシムの `dis_int()`（`esp_intr_disable`/`esp_intr_free`）が
 *  **コンソールの線を止める**。後者は「ログが出なくなる」＝診断そのものを
 *  失う形で出るので、実機で最も気づきにくい。
 *  `USART_INTNO` は `U` 付き（`18U`）なので符号なし比較になる。値の比較だけを見る。
 */
#if (ESP_SHIM_INTR_LINE0 == USART_INTNO)
#error "esp_shim_intr: CPU割込み線が コンソール(USART_INTNO) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 2) && (ESP_SHIM_INTR_LINE1 == USART_INTNO)
#error "esp_shim_intr: CPU割込み線が コンソール(USART_INTNO) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 3) && (ESP_SHIM_INTR_LINE2 == USART_INTNO)
#error "esp_shim_intr: CPU割込み線が コンソール(USART_INTNO) と衝突している。別の空き線へ移すこと"
#endif
#if (ESP_SHIM_INTR_NSLOT >= 4) && (ESP_SHIM_INTR_LINE3 == USART_INTNO)
#error "esp_shim_intr: CPU割込み線が コンソール(USART_INTNO) と衝突している。別の空き線へ移すこと"
#endif

/*
 *  (C) スロット同士の重複禁止。
 *  cfg 側の `intno N is duplicated` でも捕まるが、`.c` 側だけを編集した
 *  段階で落ちる方が早い。存在するスロットの組合せだけを見る。
 */
#if ESP_SHIM_INTR_NSLOT >= 2
#if (ESP_SHIM_INTR_LINE0 == ESP_SHIM_INTR_LINE1)
#error "esp_shim_intr: スロット同士で CPU割込み線が重複している"
#endif
#endif
#if ESP_SHIM_INTR_NSLOT >= 3
#if (ESP_SHIM_INTR_LINE0 == ESP_SHIM_INTR_LINE2) || (ESP_SHIM_INTR_LINE1 == ESP_SHIM_INTR_LINE2)
#error "esp_shim_intr: スロット同士で CPU割込み線が重複している"
#endif
#endif
#if ESP_SHIM_INTR_NSLOT >= 4
#if (ESP_SHIM_INTR_LINE0 == ESP_SHIM_INTR_LINE3) || (ESP_SHIM_INTR_LINE1 == ESP_SHIM_INTR_LINE3) \
	|| (ESP_SHIM_INTR_LINE2 == ESP_SHIM_INTR_LINE3)
#error "esp_shim_intr: スロット同士で CPU割込み線が重複している"
#endif
#endif

#endif /* ESP_SHIM_INTR_LINES_H */
