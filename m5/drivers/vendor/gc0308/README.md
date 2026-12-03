# GC0308 レジスタ表（vendored・無改変）

M5Stack CoreS3 内蔵カメラ GC0308 の初期化レジスタ列。**upstream を一字も変えて
いない**（無改変 vendoring）。

## 由来

- 上流: [espressif/esp-video-components](https://github.com/espressif/esp-video-components)
  `esp_cam_sensor/sensors/gc0308/` 配下
  - `private_include/gc0308_regs.h`（レジスタ名）
  - `include/gc0308_types.h`（`gc0308_reginfo_t` 構造体）
  - `private_include/gc0308_settings.h`（初期化列マクロ。末尾で下記 dvp 8 本を include）
  - `private_include/gc0308_dvp_8bit_*.h` 8 本（書式・解像度別の配列定義）
- 取得日: 2026-07-22（`master` ブランチの raw を取得）

## ライセンス

全ファイル **Apache-2.0**（各ファイルに per-file SPDX ヘッダあり。
`SPDX-FileCopyrightText: Espressif Systems (Shanghai) CO LTD`）。
TOPPERS ライセンスの本リポジトリに Apache-2.0 のデータファイルとして同梱する。
SPDX ヘッダは保持している。

## 使い方（このリポジトリでの位置づけ）

- 使うのは 320×240 RGB565 の 1 配列
  `gc0308_dvp_8bit_20Minput_320x240_rgb565_be_20fps_subsample` のみ。
  （ファイル名の `20Minput` = CoreS3 の専用 20MHz オシレータと一致）
- `m5/shim/m5_gc0308.cpp` の `m5_gc0308_apply_320x240_rgb565()` がこの配列を
  先頭から順に SCCB で書く。
- `gc0308_settings.h` が dvp 8 本すべてを include するため 11 ファイルを取り込むが、
  使わない 7 本の `static const` 配列は `--gc-sections` で最終 ELF から落ちる。
- upstream の `gc0308.c`（FreeRTOS / `driver/gpio.h` / `esp_cam_sensor.h` 依存）は
  **取り込まない**。必要なのはレジスタ表のデータだけ。

## 取り込まなかったもの

`gc0308.c` / `gc0308.h` / `Kconfig.gc0308` は依存が重く不要。
