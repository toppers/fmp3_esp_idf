# `tools/` の出典（ESP32-P4 統合 段2・2026-08-14）

本ディレクトリは **TOPPERS/FMP3 svn 作業コピーからの取り込み**である。
出典・取り込み範囲・除外理由をここに固定する（PLAN §3 段2 の「B-2 と同じ複製＋出典明記」）。

- 出典ツリー: `~/TOPPERS/fmp3_3.4`
  （svn `https://dev.toppers.jp/svn/fmp3/branches/3.4`、実体は `~/TOPPERS/FMP3/work/fmp3_3.4`）
- 出典ディレクトリ: `target/m5stamp_esp32p4_gcc/tools/`
- 取り込み日: 2026-08-14
- **出典は読み取り専用**。1 バイトも変更していない。

## 1. バイト同一で取り込んだもの（7 本）

`cmake/a1_p4_tools_import_audit.sh` が下記 sha256 を検査する（fail-closed）。
**これらを編集してはならない**——編集すると監査が止める。上流に追随したいときは
本ファイルの sha256 も同時に更新し、その理由をここへ書くこと。

| ファイル（本ディレクトリ相対） | sha256 |
|---|---|
| `fmp_app/fmp_app.c` | `d9e34b11ccd7a51ad60db9c1fb2fc11b9fc5e6074d9ad705227d8b6d53be3e4f` |
| `fmp_app/fmp_app.cfg` | `62ab45389fdcc7091c93ff774d032f742e538994500f5e3e7fb9f970a5919dd7` |
| `fmp_app/fmp_app.h` | `ff2059897921348fd70e975cc8c7b62a0d7611bd1165f8b6aae51887ded8c153` |
| `fmp_loader/CMakeLists.txt` | `5ef5f97aade95269cf8c7aa950e8420fb9f1179a58508187611a286b4798a6c4` |
| `fmp_loader/sdkconfig.defaults` | `5562dd87d555a453a5bab7cdf20f6fc085b31fd080fe5a5103a9b48ce7ae4913` |
| `fmp_loader/main/CMakeLists.txt` | `f493faef1677a8e5f9f689f8616a48ef802ca69fbb164cec21bcd742ae37d836` |
| `fmp_loader/main/fmp_loader.c` | `be1dcc96d1405e0185d61c5b5efb03f219cf9d667e1f049cba488b7a42687d30` |

**IDF 側の 4 本（`fmp_loader/` 直下 2 本 ＋ `main/` 2 本）を無改変で保てることが、
段2 の A/B の前提である**——「最終イメージの差は `libfmp3.a` の差だけ」が
構造的に言えるようになる（`非公開作業記録/20260814-p4-stage2/AC.md` AC-1）。

## 2. 本 repo の新規（取り込みではない・1 本）

| ファイル | 理由 |
|---|---|
| `fmp_loader/build_fmp3_lib.sh` | 上流は `configure.rb`+`make`（classic）で `libfmp3.a` を作る。本 repo の正準ビルドは CMake であり classic は 2026-07-20 に全廃済みなので、**同じ名前・同じ出力先で CMake 駆動版に差し替えた**。名前と出力先を上流に合わせてあるので、`main/CMakeLists.txt`（バイト同一の取り込み）が無改変で動く。objcopy の改名内容と cfg1_out の除外は上流と同じ（詳細は `cmake/a1_p4_make_libfmp3.sh` 冒頭） |

## 3. 取り込まなかったもの（除外の理由つき）

| 除外 | 行数 | 理由 |
|---|---:|---|
| `fmp_loader/build_fmp3_lib.sh`（上流版） | 88 | 上記 2 で置き換えた。上流版は `configure.rb`+`make` 前提で、本 repo には classic フローが存在しない |
| `fmp_loader/run_fmp_test.sh` | 58 | **`/dev/ttyACM0` を直書きしており、環境変数での上書き手段が無い**（上流 `tools/README.md` 自身が「注意」として警告している）。この PC は複数の板を同時に挿しており、そのまま使うと**別の板を焼く**。MAC を fail-closed で照合する `scripts/run_tests_p4_realhw.sh` に置き換えた |
| `fmp_loader/run_ttsp_api.sh` | 65 | 外部 TTSP3 スイート（`~/TOPPERS/ttsp3`）用。FMP3 本体の `test/` とは別物で、段2 の射程外 |
| `README.md` | 98 | 取り込まないファイル（run_fmp_test.sh 等）と取り込まないアプリ 7 本を目次として列挙しているため、そのまま持つと**嘘の一覧**になる。stage1 で `MANIFEST`/`E_PACKAGE` を外したのと同じ判断 |
| `fmp_hwlp_app/` | 169 | HWLP コプロセッサ実証アプリ。段2 の等価再現（`test/` 52 件）に不要。判断点 D で段4 以降に扱う |
| `fmp_pie_app/` `fmp_pie_mig_app/` `fmp_pie_mig2_app/` `fmp_pie_perf_app/` `fmp_pie_raster_app/` `fmp_pie_term_app/` | 計 1,067 | PIE（ベクタ）コプロセッサの実証・計測アプリ。うち mig/mig2/perf/raster/term の 5 本は **lazy PIE 用**で、lazy は判断点 D で除外済み |
| `fmp_tls_app/` | 153 | TLS 初期化の検証アプリ。TLS 自体は常時有効（`Makefile.chip:63`）だが、検証アプリは段2 に不要 |
| `fmp_perf1v_app/` | 160 | 性能計測（PIE ベクタ版）。段2 の射程外 |

**要るものだけを取り込んだ**: 2,347 行のうち取り込んだのは 7 本・約 190 行である。
除外した 7 アプリはいずれもコプロセッサ／性能計測の実証用で、
段2 の判定基準（`test/` 52 件が svn と同じ判定になること）に一切関与しない。
必要になった段（段4 以降の PIE/HWLP 再有効化、性能計測）で改めて取り込む。
