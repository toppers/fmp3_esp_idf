# `esp/p4hosted/` の取込み経緯（vendoring provenance）

段7b（esp-hosted ホスト層の FMP3 写像）。判定基準は
`非公開作業記録/20260816-p4-7b-hosted/AC.md`、実施記録は同 `README.md`。

**「参考にした」ではなく「どこから何を持ってきて何を変えたか」を書く。**

---

## 1. 出典

| 項目 | 値 |
|---|---|
| 直接の出典 repo | `~/TOPPERS/ESP32/esp32_p4`（**読み取り専用**） |
| 出典 repo HEAD | `b298550`（`docs: FMP3参照ソースの svn パス表記を tags/3.4.0 → branches/3.4 に修正`） |
| 出典ディレクトリ | `wifi_p4_module/os_adapter/`・`wifi_p4_module/esp_hosted_core/` |
| その上流 | `github.com/espressif/esp-hosted-mcu` **2.12.9**・commit `09d9e983c9fc9d425d106177110165a89072533a`（出典 repo の `esp_hosted_core/PROVENANCE.md:1-12`） |
| 取込み日 | 2026-08-16 |
| ライセンス | Apache-2.0（上流ヘッダ）／出典 repo の適合層は同 repo の条件に従う |

### 1-1. 上流ヘッダ（**契約の正本**。1 バイトも変えていない）

| 出典ファイル（`wifi_p4_module/` 相対） | 行数 | sha256 |
|---|---:|---|
| `esp_hosted_core/host/esp_hosted_os_abstraction.h` | 139 | `9a604c4f775d108fa7019f03304b46f96a3ebd5147da50e7054b6171ce939d20` |
| `esp_hosted_core/common/esp_hosted_header.h` | 44 | `0b1c053e0f1f1008fc94b5558fd85a2bc7c0f6b44a8eebe81a78a035f6a36cfe` |
| `esp_hosted_core/common/esp_hosted_interface.h` | 30 | `e310b9c7b1cda5153c1f5f89acbe238bbf8434bf94dfcdfa18aed5770f8039b9` |
| `esp_hosted_core/common/transport/esp_hosted_transport.h` | 73 | `48655157edf508955a7fa7b5941731f4f2a3863a1510da22485b1a937e07b95c` |
| `esp_hosted_core/common/transport/esp_hosted_transport_init.h` | 70 | `137dbd3eb3b6446bdf5b1f840b2389de106805b30b6e3fad80b696c3800de010` |
| `esp_hosted_core/host/drivers/transport/sdio/sdio_reg.h` | 102 | `0a5f1359839a6d14d77ebcb57bffa5d0c20846c122424483264a593b7f5d2395` |

**取込み後の sha256 は上と同一**（監査ゲート 3 が毎回バイト一致を確かめる）。

### 1-2. 適合層（改名 D-1 ＋ 改変 D-2〜D-8 を入れて取り込んだ）

| 出典ファイル | 行数 | sha256 |
|---|---:|---|
| `os_adapter/fmp3_hosted_osi.h` | 467 | `483eec22cea3fc6cb6ad87eb37a17e4854f4ffc59a05e2b25d7888d7c1f08392` |
| `os_adapter/fmp3_hosted_osi.c` | 853 | `633767b56f987d268c5c6aec168d9811599ef8422bae792fcf39285ec34b63af` |
| `os_adapter/fmp3_hosted_pools.c` | 1216 | `a0bcc7f243096a404b3b1edde9e7b758f91cb58127913c91318ae2ce7e7e5869` |
| `os_adapter/fmp3_hosted_osi.cfg` | 205 | `04c0ea293038c8317e42efb75bfae39a64ce90b00763de3fa01fb942edaec04d` |

### 1-3. **読んだが取り込んでいないもの**（射程の宣言。AC §3-2）

| 出典 | 行数 | なぜ取り込まないか |
|---|---:|---|
| `esp_hosted_core/host/drivers/transport/sdio/sdio_drv.c` | 1692 | 上流ドライバ本体。動かすには `esp_log`/`esp_err`/`esp_timer`/`esp_event`/`rpc_start`/`hci_drv`/`power_save` のスタブが 8 本以上要る。本段の主題（vtable の写像）ではない |
| `esp_hosted_core/host/drivers/transport/transport_drv.c` | 965 | 同上 |
| `esp_hosted_core/common/proto/esp_hosted_rpc.pb-c.c` | 32955 | protobuf 生成物。RPC 経由でしか到達しない |
| `esp_hosted_core/common/protobuf-c/protobuf-c/protobuf-c.c` | 3672 | 同上 |
| `host/drivers/rpc/**`・`host/api/**`・`serial`・`bt`・`power_save`・`stats` | — | RPC/`esp_wifi_*`/esp_netif/lwIP を引く。7c 以降 |
| `wifi_p4_module/esp_event_port/`・`lwip_port/`・`net/` | — | 同上（改変 D-2 の理由） |
| `wifi_p4_module/sdio_host/fmp3_sdmmc.{c,h}` | 1393 | **7a で `esp/p4sdio/` へ取込み済み**（`esp/p4sdio/IMPORT_PROVENANCE.md`） |

⇒ **本段が言えるのは「上流と同一のヘッダ定義で組んだホスト側手順が、出荷ファームの
C6 に対して成立する」まで**であり、「上流ドライバが動く」ではない。

---

## 2. 取込み先のファイル

| ファイル | 行数 | 出自 |
|---|---:|---|
| `upstream/esp_hosted_os_abstraction.h` | 139 | 取込み（無改変） |
| `upstream/esp_hosted_header.h` | 44 | 取込み（無改変） |
| `upstream/esp_hosted_interface.h` | 30 | 取込み（無改変） |
| `upstream/esp_hosted_transport.h` | 73 | 取込み（無改変） |
| `upstream/esp_hosted_transport_init.h` | 70 | 取込み（無改変） |
| `upstream/sdio_reg.h` | 102 | 取込み（無改変） |
| `p4hosted_osi.h` | 451 | 取込み（`os_adapter/fmp3_hosted_osi.h`） |
| `p4hosted_osi.c` | 906 | 取込み（`os_adapter/fmp3_hosted_osi.c`） |
| `p4hosted_pools.c` | 1216 | 取込み（`os_adapter/fmp3_hosted_pools.c`・**改名以外の改変なし**） |
| `p4hosted.cfg` | 199 | 取込み（`os_adapter/fmp3_hosted_osi.cfg`） |
| `generated/hosted_vtable_contract.h` | 148 | **生成物**（`cmake/a1_p4_hosted_vtable_check.py --emit`） |
| `app/hosted_probe/*` | — | **新規**（本 repo。H2/H3/H4 の実測台） |
| `IMPORT_DIFF.txt` | 159 | **記録**（正規化差分の固定） |

---

## 3. 改変の全数（申告制）

| # | 改変 | なぜ |
|---|---|---|
| **D-1** | 改名（`fmp3_hosted_osi*` → `p4hosted_*`、`fmp3_sdio_*` → `p4sdio_*`、`SDMMC_SEM_*`/`SDMMC_MTX` → `P4SDIO_*` ほか。全数は `cmake/a1_p4_hosted_normalize.py` の `RENAMES`） | 本 repo は 7a で SDMMC ドライバを `p4sdio_*` として取り込んだ。名前を揃えないと呼び先が無い。**監査の正規化器はこの表だけを吸収する** |
| **D-2** | `_h_event_wifi_post` / `_h_event_post` を**未配線スタブ**にした（`RET_FAIL` ＋ 計数 `p4hosted_n_event_post_unwired`） | 出典は `esp_event_port/`（esp_event 最小 shim）へ橋渡ししていたが、本段はそれを取り込まない。**黙って `RET_OK` を返さない**——「投げたことにする」と呼出し側は配送されたと信じて先へ進み、後段で理由の分からない不整合になる。呼ばれた回数が見えれば 7c の入口条件が 1 つ増えたことが数字で分かる |
| **D-3** | `_h_printf` の出力先を `syslog` から**同期出力** `p4sdio_puts()` へ | 本 repo の規律: 実機診断の根拠に非同期出力（logtask 経由）を使わない。ハング/リセット直前の行が失われ、「起きなかった」と「出力が間に合わなかった」を区別できなくなる。出典の「静的リングへ完全整形してから渡す」工夫は**残した**（バッファ寿命に関する出典の判断を消さないため） |
| **D-4** | ESP-IDF crosscore 割込み（絶対 CLIC 線 17）の引取り ISR（`fmp3_crosscore_ack_isr` ＋ `INTNO_CROSSCORE_FROM_CPU0`）を**削除** | 出典がこれを持っていた理由は「IDF の FreeRTOS-SMP が `xTaskCreate()` 内で `esp_crosscore_int_send_yield()` を撃つ」こと。本段は **FreeRTOS を 1 記号もリンクしない**（`nm` で実測）ので撃つ主体が居ない。さらに本 repo では**割込み線は C-1 CLIC シムの利用者表が唯一の正本**で、ここから線 17 を直接掴むと 7a の改変 D-3 と同じ「利用者ごとに線を写して食い違う」欠陥を新設することになる |
| **D-5** | cfg から SDMMC のカーネルオブジェクト（`SDMMC_SEM_EVT`/`SDMMC_SEM_IO`/`SDMMC_MTX` ＋ `CFG_INT`/`CRE_ISR`）を**削除** | 7a の `esp/p4sdio/p4sdio.cfg` が既に作っている。**二重定義**になる |
| **D-6** | `_h_sdio_card_init` のクロックを `20000U` 直書きから `P4SDIO_FREQ_KHZ` へ | 7a の AC-C3（構成値の**定義は 1 箇所**）。ここで数字を写すと 7a が潰した欠陥が戻る |
| **D-7** | `p4hosted_osi.c` が `generated/hosted_vtable_contract.h` を include | H1。上流ヘッダから機械生成した `offsetof` と**型**の `_Static_assert` を、**適合層ヘッダを見る TU** でコンパイルする。2026-07-09 の「隣のスロットを叩いてクラッシュ」をコンパイル時に落とすため |
| **D-8** | `_h_sdio_wait_slave_intr` に**計数**を足した（`p4hosted_n_wait_{call,ok,tmout,err,capped}`）。上限値を `P4HOSTED_SDIO_WAIT_CAP_MS`（＝出典と同じ 100）へ名前付けした。**挙動は変えていない** | BL-H-7 の教訓——「長く待つつもりが全く待たない」が**黙って**起きると、症状は別の場所の不調として現れる。0 でも印字する（「数えていない」と「0 だった」は違う） |

| **D-9** | `hosted_pool_thread_create` の `(void) act_tsk(...)` を**戻り値を見る形**へ。失敗時は**同期出力**（`p4sdio_puts`）で `tskid`/`ercd` を出し、スロットを返却して **NULL を返す**。併せて計数 `p4hosted_n_thread_{act_ok,act_fail,pool_full}` を公開（段7d・2026-08-16） | 出典は失敗を握り潰していたので「スレッドが起きなかった」ことに外から気づけない。**ただし正直に書く: これは段 7c で観測された「スレッドが走らない」の原因ではなかった**——真因は `HOSTED_TSK*` が cfg 生成値ではなくフォールバック値でコンパイルされていて**隣のタスクを起こしていた**ことで、そのとき `act_tsk` は `E_OK` を返す。根治は CMake 側の `-include kernel_cfg.h` と実測監査 `cmake/a1_p4_hosted_cfgid_audit.sh`（**取込み物は触らない対処**）。D-9 は別種の失敗（`E_ID`/`E_QOVR` 等）を見えるようにするための保険である |

**D-9 に伴う「取込み物を触らない対処」の記録（段7d）**: 上記の真因は
`p4hosted_pools.c` の**フォールバック ID 定義**（54-66 行のコメントが
「実機確認済み: 常にこのフォールバック値が使われる」と書いているもの）に在るが、
**そこは 1 バイトも変えていない**。CMake が生成済み `kernel_cfg.h` を
翻訳単位の先頭へ前置 include してフォールバックを `#ifndef` で負けさせる
（段E-seam が `fmp3_eth_pools.c`/`fmp3_lwip_pools.c` に対して採ったのと同じ手）。
**効いていることは「読んで確かめる」のではなく `-dM -E` でコンパイラが実際に
使った値を採って全数突合せする**（`cmake/a1_p4_hosted_cfgid_audit.sh`）。

### 引き継いだ設計上の要点（**変えていない**）

- **静的プール払い出し方式**（タスク 8 / セマフォ 16 / dtq 12 本 x 2 / ミューテックス 8+1 /
  アラーム 8）。`acre_tsk` 等は P4 の `libfmp3.a` に**実在する**（実測）が、
  ここで方式を変えると写像の等価性が見えなくなるので**出典のまま**にした。
  「使えないから静的プール」ではない——理由を取り違えないこと。
- **`_h_malloc_align` は `aligned_alloc`（C11）**（素の `free` で解放できることが
  esp-hosted の契約。出典が 2026-07-11 に BLE HCI TX クラッシュを根治した実装）。
- **`read_block`/`write_block` に `ESP_ADDRESS_MASK(0x3FF)` を適用しない**
  （出典が実際に踏んだバグ: `0x1F7B8` が `0x3B8` に化けて空データを読んだ）。
  `read_reg`/`write_reg` にだけ適用する。
- **タイムアウト変換のクランプ**（`TMAX_RELTIM/1000` ms・µs 換算の 32bit 折り返し回避）。
- **`_h_sdio_wait_slave_intr` は永久待ちを作らず、タイムアウトも成功で返す**
  （出典 §31 の安全網。上流 RX ループは成功のたびにレジスタを読み直す）。
- **`CLASS(CLS_PRC1)` 固定**（出典が 2026-07-10 に `CLS_ALL_PRC1` から変更した。
  `loc_cpu` は自 PE のみ有効なので、タスクが PRC2 へ移ると排他の前提が崩れる）。

---

## 4. 監査（fail-closed）

`cmake/a1_p4_hosted_import_audit.sh`。**終了コードは 3 値**——
`0`=合格 / `1`=不合格 / **`2`=検査不能**（P4 repo がこの機械に無い）。
「検査できなかった」を「合格」に読み替えない。

4 つのゲート:

1. 出典が在るか（無ければ 2）
2. 出典の sha256 が §1 の記録どおりか
3. **上流ヘッダ 6 本がバイト一致か**（契約の正本なので改変を許さない）
4. 適合層 4 本の正規化差分が `IMPORT_DIFF.txt`（159 行）と一致するか

**実際に検査していることの実演**（実測 2026-08-16）:

| 撃った内容 | 終了コード |
|---|---|
| 無改変 | **0** |
| `p4hosted_osi.c` の末尾に空の関数を 1 本足す | **1** |
| 上を戻す | **0** |
| **上流ヘッダに改行を 1 つ足す** | **1** |
| 上を戻す | **0** |

**7a の同型台本から直した点**: 7a の `a1_p4_sdio_import_audit.sh` は
「記録が無い」ゲートが `--record` 分岐より**前**にあり、新規取込みでは
`--record` を促されても実行できない（鶏と卵）。本台本は `--record` を先に処理する。

---

## 5. vtable の静的検査（H1・取込みより**先**に入れた）

`cmake/a1_p4_hosted_vtable_check.py`（抽出・生成・照合）＋
`cmake/a1_p4_hosted_vtable_selftest.sh`（positive control 10 件）。
生成物 `generated/hosted_vtable_contract.h` は**コミットする**
（「生成されなかったから通った」を作らないため、陳腐化を毎回照合する）。

**スロット数は実測 61**（SDIO トランスポート・`H_USE_MEMPOOL` 定義あり）。
PLAN §8-1 の「約 66」・7a README §12-2 の「67」は**いずれも実測値ではなかった**。

---

## 6. 出典側にあって本 repo にまだ無いもの

| 出典 | 段 |
|---|---|
| `sdio_drv.c` / `transport_drv.c`（上流 SDIO ドライバ本体） | 7c 以降 |
| RPC / protobuf / `esp_wifi_*` / `esp_hosted_api.c` | 7c 以降 |
| `esp_event_port/`（esp_event 最小 shim。改変 D-2 の相手） | 7c 以降 |
| `lwip_port/` / `net/` / `esp_netif/` | 7c より後 |
| `ble_port/`（NimBLE + NPL の FMP3 実装） | 射程外 |
| C6 スレーブファームの版 pin | 7c |
