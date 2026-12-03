# `esp/p4gfx/` の出所（段T5・2026-08-16）

**外部から新規に持ち込んだコードは 1 行も無い。** 本ディレクトリが使う上流
（M5GFX / LovyanGFX）は**既存の submodule をそのまま参照している**だけであり、
コピーも改変もしていない。以下はその内訳である。

## 1. 上流 M5GFX（submodule・**無改変**）

| 項目 | 値 |
|---|---|
| 場所 | `m5/M5GFX`（git submodule） |
| URL | `https://github.com/m5stack/M5GFX.git`（`.gitmodules`） |
| commit | `ad9b814264d4e2000e9f30070002310bbccaffc9` |
| tag | `0.2.25`（`library.json` / `library.properties` / `idf_component.yml` が一致） |
| LovyanGFX | `LGFX_VERSION 1.2.25`（`src/lgfx/v1/gitTagVersion.h`） |
| 本段での変更 | **0 行**（`git diff -- m5/M5GFX` が空であることを実測） |

本段が新たにビルド対象へ足した TU（`cmake/a1_p4_stage1.cmake` の
`A1_P4_M5GFX` ブロック）:

```
m5/M5GFX/src/lgfx/v1/*.cpp                       (LGFXBase / LGFX_Sprite / LGFX_Button / lgfx_fonts)
m5/M5GFX/src/lgfx/v1/misc/*.cpp
m5/M5GFX/src/lgfx/v1/panel/Panel_Device.cpp      ← 名指し
m5/M5GFX/src/lgfx/v1/panel/Panel_FrameBufferBase.cpp  ← 名指し
m5/M5GFX/src/lgfx/Fonts/{efont,IPA}/*.c
m5/M5GFX/src/lgfx/utility/*.c
```

**`platforms/` は 1 本も足していない**（理由は同ブロックのコメントと
`p4gfx_panel_tab5.hpp` 冒頭）。`platforms/esp32/common.hpp` は**ヘッダとして**
使う（`delay`/`millis`/`heap_alloc`/`gpio_hi`/`isEmbeddedMemory` はすべて
static inline なので .cpp は要らない）。

## 2. 本 repo 内からの写し（**外部由来ではない**・申告）

| ファイル | 出所 | 関係 |
|---|---|---|
| `ldfrag/p4_mem_high.ld` | `esp/p4shim/p4_mem_high.ld` | **バイト同一**（`cmp` で実測） |
| `ldfrag/p4_bss_high.ld` | `esp/p4shim/p4_bss_high.ld` | **バイト同一** |
| `ldfrag/p4_iram_extra.ld` | `esp/p4shim/p4_iram_extra.ld` | **バイト同一** |
| `ldfrag/p4_dram_extra.ld` | `esp/p4shim/p4_dram_extra.ld` | **改変**（`.init_array`/`.ctors` の集約を追加。ファイル冒頭に理由） |
| `p4gfx_cxx_runtime.cpp` | `m5/compat/cxx_runtime.cpp`（S3/LX6 の m5 構成用） | **改変**（確保先を `esp_shim_*` から newlib `malloc/free` へ／顕在化を `p4shim_puts` へ／`abort()` を使わない。ファイル冒頭に 3 点とも明記） |

`esp/p4shim/` を書き換えずに別ディレクトリへ置いたのは、段v-2 の表示構成と
段E-seam の Ethernet 構成が現に `esp/p4shim/` を使っており、そこへ C++ 専用の
記号を足す理由が無いからである（7d が `esp/p4hosted/net/ldfrag/` を別に置いたのと
同じ作法）。

## 3. 参照した一次資料（読んだだけ・コピーしていない）

| 資料 | 使い方 |
|---|---|
| `m5/M5GFX/src/lgfx/v1/platforms/esp32p4/Panel_DSI.cpp:113-155` | 行頭ポインタ配列の張り方（式）と、色深度 `rgb565_nonswapped` の根拠 |
| `m5/M5GFX/src/M5GFX.h:268-273` | `M5GFX::init(Panel_Device*)` が autodetect を通らないことの根拠 |
| `m5/M5GFX/src/lgfx/v1/panel/Panel_FrameBufferBase.cpp:24-52` | キャッシュ書き戻しが上流側で行われることの根拠（監査 `cmake/a1_p4_gfx_cachewb_audit.sh` の対象） |
| `esp-idf/components/esp_lcd/dsi/esp_lcd_panel_dpi.c:105-109, 598-621` | underrun と内蔵パターンの挙動（H7-e / H7-g の設計） |
| `esp-idf/components/soc/esp32p4/register/hw_ver1/soc/mipi_dsi_{host,bridge}_reg.h` | H7-g で読むレジスタの番地 |
