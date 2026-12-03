# `esp/p4probe/` — ESP32-P4 ボードの**読み取り専用**実測ツール

新しい P4 基板を受け取ったときに「**何が載っていて、どのアドレスに居るのか**」を
実機で確かめるための小さな ESP-IDF アプリを置く。2026-08-15・段T2（Tab5）で新設。

## 位置づけ（ここを取り違えないこと）

- **FMP3 は起動しない。** これは方式(a)（`fmp_loader`）の**殻の部分だけ**を使う
  素の ESP-IDF アプリで、`app_main` から IDF のドライバを呼ぶ。
  ⇒ ここで得た結果は「**板にこう付いている**」の証拠であって、
  「**FMP3 からこう扱える**」の証拠ではない。後者を主張したいなら、
  段E の Ethernet がやったようにシムを書く段が別に要る。
- なぜ IDF のドライバをそのまま使うか: **読み口をベンダ純正の既知良品にする**ため。
  自前で I2C を bit-bang すると、ACK が出ないときに「板に無い」のか
  「自分の I2C が悪い」のかを分けられない。

## 安全の規律（**破らないこと**）

Tab5 の IO エキスパンダ（PI4IOE5V6408 @0x43/0x44）は **LCD リセット・タッチリセット・
C6 電源**などの電源系を握っている（`m5/M5GFX/src/M5GFX.cpp:2539-2568`）。
不用意な書込みは、電源を落とす／入れる操作になりうる。

⇒ **`p4probe` 配下は I2C に「データを書く」ことを一切しない。** 具体的には:

1. 使う API は `i2c_master_probe()`（START+アドレス+STOP。データを送らない。
   実装は `esp-idf/components/esp_driver_i2c/i2c_master.c:1370-1379`）と
   `i2c_master_transmit_receive()`（レジスタポインタを送って読む形）**だけ**。
2. `i2c_master_transmit()` 等の「書く」API は `#pragma GCC poison` で
   **コンパイル時に禁止**する（うっかり呼んだ瞬間にビルドが止まる）。
3. 読むレジスタは**ソース内の表に列挙したものだけ**。

この規律を緩める必要が出たら、**まず何をどの順で書くかを決めて記録してから**にすること。

## 使い方

```bash
export IDF_PATH=$PWD/esp-idf IDF_TOOLS_PATH=$HOME/tools/espressif; . $IDF_PATH/export.sh
cd esp/p4probe/i2c_scan && idf.py build && cd -
PROJ=$PWD/esp/p4probe/i2c_scan APP_BIN=i2c_scan.bin DUT=tab5 \
    OUT=build/tab5-i2c.log bash esp/boot/flash_and_capture_p4_usj.sh
```

書込み先の板は `esp/boot/flash_and_capture_p4_usj.sh` が **MAC で fail-closed に**
選ぶ（`DUT=m5stamp|poep4|tab5`）。板を間違えて焼く事故はここで止まる。

## 記録

- 段T2（Tab5）の実測: `非公開作業記録/20260815-tab5-stageT12/README.md` §4
