# `esp/p4m5u/` の出所（段T7・2026-08-18）

**外部から新規に持ち込んだコードは 1 行も無い。** 本ディレクトリが使う上流
（M5Unified / M5GFX）は**既存の submodule をそのまま参照している**だけであり、
コピーも改変もしていない。

## 1. 上流 M5Unified（submodule・**無改変**）

| 項目 | 値 |
|---|---|
| 場所 | `m5/M5Unified`（git submodule） |
| URL | `https://github.com/m5stack/M5Unified.git`（`.gitmodules`） |
| commit | `b1ffcc677014ed8bd01e5a1f240736ae654bfe12` |
| tag | `0.2.18` |
| 本段での変更 | **0 行**（`git diff -- m5/M5Unified` が空であることを実測） |

本段が新たにビルド対象へ足した上流 TU（`cmake/a1_p4_stage1.cmake` の
`A1_P4_M5UNIFIED` ブロック）は**ちょうど 1 本**である:

```
m5/M5Unified/src/utility/Touch_Class.cpp
```

これが `M5.Touch` の実体——タップ／ホールド／フリック／ドラッグ／
連続クリック数の状態機械そのものである（147 行）。**1 行も書き写していない。**

追加で要る `-I` は **1 本だけ**（実測。13 本の候補から貪欲に削って残ったもの）:

```
esp-idf/components/esp_driver_i2s/include
```

（`Touch_Class.hpp` -> `<M5GFX.h>` -> `platforms/device.hpp` が
`__has_include(<driver/i2s_std.h>)` を試すため。外すとコンパイルが通らない。
他の 12 本は外しても通ることを実測で確かめた。）

### 足していない上流 TU と、その理由（**申告**）

| 足さなかったもの | 理由 |
|---|---|
| `m5/M5Unified/src/M5Unified.cpp` | `_begin()` が `Power.begin()` を**無条件に**呼び、Tab5 では IO エキスパンダ **0x44** へ 5 レジスタ書く（下記 §3）。加えて全 35 TU を建てると**未定義記号が 77 増える**（実測） |
| `m5/M5Unified/src/utility/Power_Class.cpp` | 上記の 0x44 書込みの本体（`reg_array_0x44`） |
| `m5/M5GFX/src/M5GFX.cpp`（`M5GFX` クラス） | Tab5 autodetect が同じ 0x44 へ書く（`reg_data_io2`）。かつ未定義記号が 11 増える（段T5 の実測を本段で再現） |
| `Speaker_Class` / `Mic_Class` / `IMU_Class` / `RTC_Class` / `LED_*` / `Button_Class` | 本段の目的（`M5.begin`/`M5.Display`/`M5.Touch`）に要らない。i2s/rmt/nvs/esp_sleep を引き込む |

### リンクの費用（**実測**。基準線＝段T5 の `p4gfx_objs`・増分の未定義記号）

| 足すもの | 追加 `-I` | 増分の未定義記号 |
|---|---|---|
| `utility/Touch_Class.cpp` | 1 | **0** |
| `M5GFX.cpp`（M5GFX クラス） | 11 | 11 |
| M5Unified 全 35 TU ＋ `M5GFX.cpp` | 13 | **77** |

77 の内訳: i2s 11・rmt 11・`lgfx::v1::i2c` 12・nvs 6・esp_sleep 系 7・
FreeRTOS 5・lgfx gpio 3・libstdc++ 4・その他 18。

## 2. 上流 M5GFX（submodule・**無改変**）

段T5（`esp/p4gfx/IMPORT_PROVENANCE.md`）と同じ commit（`ad9b8142`・tag `0.2.25`）。
本段が新たに使うのは `lgfx/v1/Touch.hpp` の **`ITouch` インタフェース**だけで、
これはヘッダであり TU を足していない。`Panel_Device::setTouch()` /
`touchCalibrate()` / `setCalibrate()` / `convertRawXY()`（＝座標変換のアフィン）は
段T5 が既にビルド対象にしている `Panel_Device.cpp` の中に在る。

**`platforms/esp32p4/Touch_ST7123.cpp` は使っていない**——`lgfx::v1::i2c`
（ESP-IDF の i2c ドライバ）を要求するため。本 repo は段v-2/段T6 の
ビットバン I2C（`esp/p4disp/p4disp_i2c.c`）を実機で通している。

## 3. 上流の 0x44 書込み経路（**読んだ結果の逐語記録**）

`m5/M5Unified/src/utility/Power_Class.cpp` `Power_Class::begin()`、
`case board_t::board_M5Tab5:` の `reg_array_0x44`（上流のコメント図つき）:

```
///     +--------- CHG_EN            bit7
///     |+-------- CHG_STAT          bit6
///     ||+------- nCHG_QC_EN        bit5
///     |||+------ PWROFF_PLUSE      bit4   <- 本プロジェクトが触らないと決めたビット
///     ||||+----- USB5V_EN          bit3
///     |||||+---- NC                bit2
///     ||||||+--- NC                bit1
///     |||||||+-- WLAN_PWR_EN       bit0   <- 同上
0x05, 0b10000001,   // OUT_SET
0x03, 0b10110001,   // IO_DIR      (bit4 = PWROFF_PLUSE を出力にする)
0x07, 0b00000110,   // OUT_H_IM
0x0D, 0b00001000,   // PULL_SEL
0x0B, 0b00001000,   // PULL_EN
```

`m5/M5GFX/src/M5GFX.cpp` の Tab5 autodetect（`pi4io2_i2c_addr = 0x44`）:

```
static constexpr const uint8_t reg_data_io2[] = {
  0x03, 0b10111001, 0,   // PI4IO_REG_IO_DIR
  0x07, 0b00000110, 0,   // PI4IO_REG_OUT_H_IM
  0x0D, 0b10111001, 0,   // PI4IO_REG_PULL_SEL
  0x0B, 0b11111001, 0,   // PI4IO_REG_PULL_EN
  0x09, 0b01000000, 0,   // PI4IO_REG_IN_DEF_STA
  0x11, 0b10111111, 0,   // PI4IO_REG_INT_MASK
  0x05, 0b10001001, 0,   // PI4IO_REG_OUT_SET
  0xFF,0xFF,0xFF,
};
i2c_write_register8_array(in_i2c_port, pi4io2_i2c_addr, reg_data_io2, 100000);
```

**どちらもリンクしていないことを、ビルドのたびに機械で確かめる**:
`cmake/a1_p4_m5u_exp44_audit.py`（fail-closed。判別力の実演は `--selftest`）。

## 4. 上流が Tab5 に与えているタッチの設定値（`M5GFX.cpp:2704-2723`・**写した**）

```
cfg.pin_rst = -1;  cfg.pin_int = GPIO_NUM_23;  cfg.freq = 400000;
cfg.x_min = 0;  cfg.x_max = 719;  cfg.y_min = 0;  cfg.y_max = 1279;
cfg.bus_shared = false;  cfg.offset_rotation = 0;
```

本段の `p4m5u_m5.cpp` はこの値をそのまま使う（`pin_sda`/`pin_scl`/`i2c_port` は
本 repo のビットバン I2C が別に持つので写していない）。

## 5. 本 repo が書いたファイル（**上流由来ではない**）

| ファイル | 内容 |
|---|---|
| `p4m5u_touch_tab5.{hpp,cpp}` | `lgfx::v1::ITouch` の実装（段T6 の `esp/p4touch` へ橋渡し）＝**本段が書いた唯一の継ぎ目** |
| `p4m5u_m5.{hpp,cpp}` | `M5.begin()`/`M5.update()`/`M5.Display`/`M5.Touch`/`M5.getBoard()` の facade |
| `p4m5u_api.{h,cpp}` | C の入口（判定を持たない） |
| `app/m5u_probe/` | 判定アプリ（C） |

`operator new` / `.init_array` 走査などの C++ ランタイムは段T5 の
`esp/p4gfx/p4gfx_cxx_runtime.cpp` を**そのまま使う**（本段は 1 行も足していない）。
