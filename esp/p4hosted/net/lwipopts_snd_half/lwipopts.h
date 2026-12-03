/*
 *  ESP32-P4 + ESP-Hosted — lwIP 設定の**重ね書き**: 送信窓を半分にする（条件 H）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 *
 *  ============================================================================
 *  これは **positive control** である（速くするためのファイルではない）
 *  ============================================================================
 *  段 P4-TCPSND（`非公開作業記録/20260818-p4-tcp-sndbuf/`）の実験条件 H。
 *  送信窓 `TCP_SND_BUF` を土台の **4 x MSS = 5 840 B から 2 x MSS = 2 920 B へ
 *  半分に減らす**。
 *
 *  **なぜ「遅くなる版」を作るのか**: 「窓を上げたら速くなった」だけでは
 *  **窓が天井である証拠にならない**——同時に増やしたメモリやセグメント数の
 *  効果かもしれないし、たまたま電波が良かっただけかもしれない。
 *  **窓が律速なら、減らせば必ず遅くなる。**遅くならなければ律速ではない。
 *  ⇒ この対照を撃たずに条件 B の結果を結論にしない（段 AC の E1-nc）。
 *
 *  ============================================================================
 *  **変えるのは 1 個だけ**である（ここが条件 B との違い）
 *  ============================================================================
 *  条件 B は窓を上げるために `MEM_SIZE` 等も一緒に上げざるを得なかったが、
 *  こちらは**減らす**方向なので、他は 1 つも動かさなくてよい。
 *
 *    - `MEMP_NUM_TCP_SEG`（土台 16）・`MEM_SIZE`（土台 16 KB）はそのまま。
 *      窓が小さくなる方向なので、必要量は減りこそすれ増えない。
 *
 *  ⇒ **書き換えるのは `TCP_SND_BUF` の 1 マクロだけ**である。
 *
 *  **ただし派生値が 1 つ黙って動く（実測して気付いた。書いておく）**:
 *  土台は `TCP_SND_QUEUELEN` を**値ではなく式**
 *  `((4 * TCP_SND_BUF) / TCP_MSS)` で定義している（`lwipopts.h:164`）。
 *  マクロは遅延展開なので、`TCP_SND_BUF` を下げると
 *  **`TCP_SND_QUEUELEN` も 16 -> 8 へ自動的に下がる**（プリプロセッサで実測。
 *  `非公開作業記録/20260818-p4-tcp-sndbuf/logs/22-lwipopts-effective.txt`）。
 *    - lwIP の制約 `TCP_SND_QUEUELEN >= (2 * TCP_SND_BUF) / TCP_MSS`
 *      = 2 * 2920 / 1460 = 4 は満たす（8 >= 4）。
 *    - `MEMP_NUM_TCP_SEG`(16) >= `TCP_SND_QUEUELEN`(8) も満たす。
 *    - **律速にはならない**: 窓 2 920 B は 2 セグメント分であり、
 *      8 本のキュー長より**バイト上限の方が先に効く**（7g §7-1 の C5 と同じ理屈）。
 *  ⇒ 「窓だけを動かした」という主張は**実質的に**成り立つが、
 *    **文字どおり 1 個だけではない**。混ぜて書かない。
 *
 *  ============================================================================
 *  使い方
 *  ============================================================================
 *    (1) PORT_EXTRA=$PWD/esp/p4hosted/net/lwipopts_snd_half \
 *        OUT_DIR=$PWD/esp/lib/lwip_esp32p4_espidf_snd_half \
 *          bash esp/boot/build_lwip_lib_espidf_esp32p4.sh
 *    (2) `-DA1_P4_HOSTED_DNS=ON -DA1_P4_HOSTED_TCP_SND=half`
 */
#ifndef P4HOSTED_LWIPOPTS_SND_HALF_H
#define P4HOSTED_LWIPOPTS_SND_HALF_H

#include "../lwipopts_dns/lwipopts.h"

#undef TCP_SND_BUF
#define TCP_SND_BUF					(2 * TCP_MSS)

#endif /* P4HOSTED_LWIPOPTS_SND_HALF_H */
