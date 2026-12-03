# `esp/p4hosted/upstream/proto/` — 取込みの出典（判断点 C 第 2 段・2026-08-16）

**このディレクトリの 2 本はビルドされない。** リンクもインクルードもしない。
`cmake/a1_p4_rpc_proto_extract.py` が **RPC ID と field 番号を機械抽出する入力**
としてのみ使う（抽出結果は `esp/p4hosted/generated/hosted_rpc_ids.h`）。

---

## 1. 出典

| 項目 | 値 |
|---|---|
| 出典 repo | `esp32_p4`（非公開の移植元リポジトリ。**参照専用で凍結中**——P4 統合計画 §9 判断点 C） |
| 出典 repo の HEAD（取込み時点） | `b298550f21bdd2cef888b49af196dbf512d385a5` |
| 出典ディレクトリ | `wifi_p4_module/esp_hosted_core/common/proto/` |
| その上流 | `github.com/espressif/esp-hosted-mcu` 2.12.9・commit `09d9e983c9fc9d425d106177110165a89072533a`（出典 repo の `esp_hosted_core/PROVENANCE.md:1-12`。段7b の `esp/p4hosted/IMPORT_PROVENANCE.md` と同一の上流） |
| 取込み日 | 2026-08-16 |
| ライセンス | Apache-2.0（protobuf-c が生成した上流コード。ヘッダの表示はそのまま） |
| 改変 | **無し（1 バイトも変えていない）** |

| ファイル | 行数 | バイト数 | sha256 |
|---|---:|---:|---|
| `esp_hosted_rpc.pb-c.c` | 32955 | 1108490 | `6bc55f20d35949d405e5fa8108254b3ff243ab5c76b7d6a7569678f91f9bc180` |
| `esp_hosted_rpc.pb-c.h` | 12925 | 510097 | `7dc7689a48669526a2a2f3e63a19453be11378ed104935ab7ccc23845ec9405e` |

出典側の同ファイルとバイト同一であることは取込み時に `cmp` で確認した
（実施記録: `非公開作業記録/20260816-p4-decision-c-selfcontain/README.md`）。

---

## 2. なぜ取り込んだのか（判断点 C 第 2 段）

段 7c の配線は、この 2 本を**出典 repo から直接読んでいた**。そのため

- 出典 repo が無い機械では RPC ID の抽出照合が rc=2（検査不能）になり、
  **検査そのものが消えていた**（`非公開作業記録/20260816-p4-decision-c-inventory/README.md` §4 の C-3）。
- 抽出器の positive control（`cmake/a1_p4_rpc_proto_selftest.sh`、9 件）も
  同じ理由で**実演できなかった**（同 C-4）。

選択肢は 2 つあった:

| 案 | 内容 | repo への追加 | 失うもの |
|---|---|---:|---|
| (i) 生成物の sha を基準にする | `hosted_rpc_ids.h` の sha256 を固定し、それとだけ照合 | 0 バイト | **抽出器が壊れていないことを二度と測れない**。positive control も実演不能のまま |
| (ii) 抽出元を取り込む | この 2 本をバイト同一で取り込み、毎回**抽出し直して**生成物と照合 | 1618587 バイト（.c ＋ .h） | — |

**(ii) を採った。** 根拠:

1. 判定基準 `AC.md` G1 は「改修後の 4 監査が repo 内基準照合で rc=0」を求めており、
   C-4（positive control）はそもそも抽出元が無ければ**1 件も実演できない**。
   (i) では G1 を満たせない。
2. (i) の「生成物 sha との照合」は、生成物が固まっていることしか言わない。
   (ii) は「抽出元 → 抽出器 → 生成物」の鎖全体を毎回再実行するので**厳密に強い**。
3. 追加は 1.6 MB のテキスト。本 repo の pack は 22.17 MiB（`git count-objects -vH`、
   esp-idf submodule を除く）であり、テキストは圧縮が効く。許容できると判断した。

---

## 3. 継続監査

| 何を | どこが見るか |
|---|---|
| この 2 本が取込み時から動いていないか | `cmake/a1_p4_rpc_ids_audit.sh` の基準照合（`IMPORT_BASELINE.txt`） |
| 生成物がこの 2 本と食い違っていないか | 同台本が毎 configure で**抽出し直して**照合 |
| この 2 本が出典 repo と 1 バイトも違わないか | 同台本の「出典突合」（出典が在る機械のみ。無ければ **skip と明示**） |
| 抽出器が実ズレを検知するか | `cmake/a1_p4_rpc_proto_selftest.sh`（positive control 9 件・repo 内で完結） |
