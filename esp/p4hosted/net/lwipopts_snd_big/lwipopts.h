/*
 *  ESP32-P4 + ESP-Hosted — lwIP 設定の**重ね書き**: 送信窓を上流と同等へ拡大（条件 B）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  何のためのファイルか
 *  ============================================================================
 *  段 P4-TCPSND（`非公開作業記録/20260818-p4-tcp-sndbuf/`）の**実験用**である。
 *  7g §7 が「スループットの天井の第一候補」と名指しした
 *  **lwIP の送信窓 `TCP_SND_BUF = 4 * TCP_MSS = 5840 B`** を、
 *  上流 esp-hosted-mcu と同じ **65 534 B** へ上げる。
 *
 *  **既定ではない。**`-DA1_P4_HOSTED_TCP_SND=big` を明示したときだけ探索路に入る
 *  （`cmake/a1_p4_stage1.cmake`）。既定ビルドと golden は 1 ビットも動かない。
 *
 *  ============================================================================
 *  なぜ「重ね書き」なのか（土台を編集しない理由）
 *  ============================================================================
 *  土台 `esp/eth/lwip_port/include/lwipopts.h` は**取込み物**であり、
 *  `esp/eth/IMPORT_PROVENANCE.md` に sha256 登録されて
 *  `cmake/a1_p4_eth_import_audit.sh` が毎回照合する。1 バイト触れば監査が落ち、
 *  通すには sha256 の録り直しが要るが、**録り直しは退行を隠す装置になり得る**。
 *  ⇒ 探索路の手前に置いて、土台を相対パスで取り込んでから**必要な分だけ上書き**する
 *    （方式の正本は `../lwipopts_dns/lwipopts.h` の冒頭）。
 *
 *  ============================================================================
 *  何を、いくつ変えるのか（**勘で決めない**）
 *  ============================================================================
 *  土台の値（`esp/eth/lwip_port/include/lwipopts.h:131,160-164`）:
 *      MEM_SIZE          16 * 1024
 *      MEMP_NUM_TCP_SEG  16
 *      TCP_MSS           1460
 *      TCP_WND           (4 * TCP_MSS)   ← **本ファイルは触らない**（受信窓は別項目）
 *      TCP_SND_BUF       (4 * TCP_MSS)   = 5 840
 *      TCP_SND_QUEUELEN  ((4 * TCP_SND_BUF) / TCP_MSS) = 16
 *
 *  (1) `TCP_SND_BUF` = **65 534**。
 *      上流 esp-hosted-mcu `docs/performance_optimization.md:82-83` の
 *      `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=65534` と同値。65 535 ではないのは、
 *      lwIP の `tcpwnd_size_t` が（`LWIP_WND_SCALE=0` の本構成では）u16_t であり、
 *      **上限いっぱいを使うと内部の加算で折り返す**ため——上流が 65534 に
 *      している理由もそこだと読める（**推測**。上流は理由を書いていない）。
 *
 *  (2) `TCP_SND_QUEUELEN` = **180**。
 *      lwIP `opt.h` の制約は `TCP_SND_QUEUELEN >= (2 * TCP_SND_BUF) / TCP_MSS`
 *      = 2 * 65534 / 1460 = 89.8 -> 90。土台と同じ式
 *      `(4 * TCP_SND_BUF) / TCP_MSS` = 179.5 -> 179 に丸め上げて **180** にした。
 *      **足りなければ lwIP 自身が `#error` で止まる**（fail-closed）。
 *
 *  (3) `MEMP_NUM_TCP_SEG` = **180**。
 *      lwIP の検査 `MEMP_NUM_TCP_SEG >= TCP_SND_QUEUELEN`（`tcp.c` の
 *      `#if TCP_SND_QUEUELEN > MEMP_NUM_TCP_SEG #error`）を満たすため。
 *      `struct tcp_seg` は約 24 B なので増分は約 4 KB。
 *
 *  (4) `MEM_SIZE` = **160 * 1024**。
 *      socket の `send()` は `tcp_write(..., TCP_WRITE_FLAG_COPY)` 経由で
 *      **PBUF_RAM を mem ヒープから取る**ので、未確認分 65 534 B が丸ごと
 *      ヒープに載る。土台の 16 KB では**確保に失敗して送信が止まる**
 *      （窓を上げた意味が消える）。65.5 KB に対して 2.4 倍の余裕を取った。
 *
 *      **RAM は足りるか（数える）**: これらは `liblwip.a` の .bss なので
 *      `esp/p4hosted/net/ldfrag/p4_bss_high.ld` により RAM_HIGH へ入る。
 *        RAM_HIGH の容量        0x60000 = 393 216 B（`p4_mem_high.ld:28`）
 *        現状の liblwip.a .bss   97 664 B（同 ldfrag の冒頭コメント・実測）
 *        target_heap             65 536 B
 *        本ファイルの増分        (160-16) KB + 約 4 KB = 約 151 KB
 *        合計                    約 315 KB < 393 KB
 *      ⇒ 足りる（**入らなければリンカが `region RAM_HIGH overflowed` で止まる**
 *        ——ここも fail-closed である）。
 *
 *  **`TCP_WND` は変えない。** 受信窓を一緒に動かすと、送信窓の効果と受信の変化が
 *  分離できなくなる（段 AC の E2 が「受信は変わらないはず」を対照に使っている）。
 *
 *  ============================================================================
 *  使い方（**2 箇所で同じヘッダを使わないと無言で壊れる**）
 *  ============================================================================
 *    (1) liblwip.a:
 *          PORT_EXTRA=$PWD/esp/p4hosted/net/lwipopts_snd_big \
 *          OUT_DIR=$PWD/esp/lib/lwip_esp32p4_espidf_snd_big \
 *            bash esp/boot/build_lwip_lib_espidf_esp32p4.sh
 *    (2) アプリ: `-DA1_P4_HOSTED_DNS=ON -DA1_P4_HOSTED_TCP_SND=big`
 *        （無ければ CMake が FATAL_ERROR で止まる）
 */
#ifndef P4HOSTED_LWIPOPTS_SND_BIG_H
#define P4HOSTED_LWIPOPTS_SND_BIG_H

/*
 *  DNS 版の重ね書きを土台にする（そちらが更に取込み物を取り込む）。
 *  **DNS を一緒に載せるのは、段 7g-H3c-live の判定 63 件をそのまま採るため**
 *  （E4 の非退行を「同じ判定の集合」で比べる）。
 */
#include "../lwipopts_dns/lwipopts.h"

#undef MEM_SIZE
#define MEM_SIZE					(160 * 1024)

#undef MEMP_NUM_TCP_SEG
#define MEMP_NUM_TCP_SEG			180

#undef TCP_SND_BUF
#define TCP_SND_BUF					65534

#undef TCP_SND_QUEUELEN
#define TCP_SND_QUEUELEN			180

#endif /* P4HOSTED_LWIPOPTS_SND_BIG_H */
