#!/usr/bin/env python3
"""CMakePresets.json の description から golden sha256 を **機械抽出**する。

なぜ要るか（統合レビュー 2 の B-2）:
  `preset-matrix-run.sh` は golden を **case 文にハードコードした写し**で持っていた。
  写しは更新規律に依存する ⇒ 実際に **stale になり `seam-s3-m5` が偽 DIFF になった**
  （`非公開作業記録/20260730-unl-cpu-same-type-matrix.txt` の s3-m5 行）。
  ⇒ **正本（description）から読む。写しを作らない。**

fail-closed:
  - JSON が読めない / preset が見つからない / sha 候補が **1 個でない** ⇒ **非 0 で終了**。
    （0 個なら「照合しない」を「一致」と誤読しない。2 個以上なら曖昧なので止める。）

抽出規則:
  `golden` の後 60 文字以内に現れる `sha256=<64 桁 hex>` を拾う。
  ⇒ `旧値: <hex>` や `旧 <hex>…` は **`sha256=` を伴わない**ので拾わない。
  ⇒ `seam-s3-m5-wifi` の「新 golden sha256=…」も拾える。

NO_ABSOLUTE_GOLDEN（2026-08-07 追加）:
  description に**厳密に 1 個**のリテラル `GOLDEN_STATUS=NO_ABSOLUTE_GOLDEN` が
  在れば、その preset は絶対基準を持たない（＝**「記録が無い」という記録**）として
  値 `NO_ABSOLUTE_GOLDEN` を返す（sha256 抽出はしない）。
  これは「記録が無い」であって「記録が壊れている」ではない ⇒ 区別する:
    - マーカーが **2 個以上** ⇒ 曖昧 ⇒ **fail-closed**（壊れている）。
    - マーカーが **1 個**、かつ同じ description に `golden…sha256=<hex>` の
      候補も見つかる ⇒ 「基準が無い」と「基準がある」が同時に主張されている
      ⇒ **矛盾** ⇒ **fail-closed**（壊れている）。
    - マーカーが **0 個** ⇒ 従来どおり sha256 抽出（0 個/2 個以上は従来どおり fail-closed）。
  ⇒ 経緯としての旧 sha 値（`旧記録値（もはや基準ではない。値: <hex>）` 等）は
    `sha256=` を伴わない表記で description に残してよい（拾われない）。
  背景: `非公開作業記録/20260807-main-review/README.md` A-1・
  `非公開作業記録/20260807-main-review/dev-agent-prompt-4.md` §2。

--names（2026-08-04 追加）:
  **ビルド対象の preset 名を `CMakePresets.json` から機械的に列挙する。**
  なぜ要るか: `preset-matrix-run.sh` の `PRESETS=ALL` が **7 構成の写しをハードコード**
  しており、**腐っていた**（`seam-lx6-m5-wifi` / `seam-s3-m5-factory` / `seam-lx6-m5-factory`
  の 3 本が落ちていた）。golden の写しを廃した B-2 と**同じ欠陥が preset 名の側に残っていた**。
  ⇒ **名前の直書きをやめ、構造から決める。**
  判定は**構造のみ**（名前の直書きをしない）:
    - `buildPresets` の非 hidden エントリで、
    - その `configurePreset` が `configurePresets` に在り・非 hidden・`binaryDir` を持つもの。
    （`seam-base` は `hidden: true` かつ `binaryDir` 無しなので、名前で除かなくても落ちる。）
  build preset 名と configure preset 名が食い違う場合は **fail-closed で止まる**
    （呼び出し側は 1 つの名前で configure と build の両方を回すため）。

使い方:
    python3 golden_from_presets.py            # 全 seam preset を "<name> <sha>" で出す
    python3 golden_from_presets.py seam-s3-m5 # 1 個だけ（sha のみ）
    python3 golden_from_presets.py --names    # ビルド対象 preset 名（1 行 1 個）
    PRESETS_FILE=... python3 …                # 別ファイル（NC 用）

2026-08-06（フェーズ0 0-8）: `非公開作業記録/20260730-golden-path-independence/`
から`scripts/`へ昇格した（GATEの再現性が過去のsteeringディレクトリを
掘り当てられるかに依存する状態を解消。詳細
`非公開作業記録/20260806-phase0-8-matrix-scripts-promotion/RESULT.md`）。
コード内容は無改変（リポジトリルート解決の相対パスのみ`../..`→`..`へ調整）。
"""
import json
import os
import re
import sys

GOLDEN_RE = re.compile(r'golden.{0,60}?sha256=([0-9a-f]{64})', re.S)
NO_ABSOLUTE_GOLDEN = 'NO_ABSOLUTE_GOLDEN'
NO_ABS_MARKER_RE = re.compile(r'GOLDEN_STATUS=NO_ABSOLUTE_GOLDEN')


def strip_jsonc(text):
    """CMakePresets.json は `//` コメントを含む（cmake は許容する）。
    文字列リテラルの中の `//` を消さないよう状態機械で剥がす。"""
    out = []
    i, n = 0, len(text)
    in_str = False
    while i < n:
        c = text[i]
        if in_str:
            out.append(c)
            if c == '\\' and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if c == '"':
                in_str = False
            i += 1
            continue
        if c == '"':
            in_str = True
            out.append(c)
            i += 1
            continue
        if c == '/' and i + 1 < n and text[i + 1] == '/':
            while i < n and text[i] != '\n':
                i += 1
            continue
        out.append(c)
        i += 1
    return ''.join(out)


def load(path):
    with open(path, encoding='utf-8') as f:
        raw = f.read()
    return json.loads(strip_jsonc(raw))


def goldens(path):
    doc = load(path)
    res = {}
    for p in doc.get('configurePresets', []):
        name = p.get('name', '')
        if not name.startswith('seam-') or name == 'seam-base':
            continue
        if p.get('hidden'):
            continue
        desc = p.get('description', '')
        marker_hits = NO_ABS_MARKER_RE.findall(desc)
        hits = GOLDEN_RE.findall(desc)
        uniq = sorted(set(hits))
        if len(marker_hits) > 1:
            raise SystemExit(
                "golden 抽出に失敗: preset %s の NO_ABSOLUTE_GOLDEN マーカーが %d 個。\n"
                "  ⇒ 「記録が無い」ではなく「記録が壊れている」。**曖昧なまま照合しない。**"
                % (name, len(marker_hits)))
        if len(marker_hits) == 1 and uniq:
            raise SystemExit(
                "golden 抽出に失敗: preset %s は NO_ABSOLUTE_GOLDEN マーカーと\n"
                "  golden…sha256= 候補 (%s) が同時に存在する（矛盾）。\n"
                "  ⇒ 「記録が無い」と「記録がある」を同時に主張している。**曖昧なまま照合しない。**"
                % (name, ', '.join(s[:8] + '…' for s in uniq)))
        if len(marker_hits) == 1:
            res[name] = NO_ABSOLUTE_GOLDEN
            continue
        if len(uniq) != 1:
            raise SystemExit(
                "golden 抽出に失敗: preset %s の sha 候補が %d 個 (%s)\n"
                "  ⇒ description を直すか本抽出規則を直すこと。**曖昧なまま照合しない。**"
                % (name, len(uniq), ', '.join(s[:8] + '…' for s in uniq)))
        res[name] = uniq[0]
    if not res:
        raise SystemExit("seam preset が 1 つも見つからない: %s" % path)
    return res


def buildable(path):
    """`cmake --preset X && cmake --build --preset X` が回せる X を**構造から**列挙する。

    写しを作らないためのもの。名前で除外している preset は 1 つも無い。
    """
    doc = load(path)
    cfg = {}
    for p in doc.get('configurePresets', []):
        name = p.get('name')
        if not name or p.get('hidden'):
            continue
        if not p.get('binaryDir'):
            #  build 先が決まらない preset は「基底（inherits 用）」であって
            #    ビルド対象ではない。名前ではなくこの構造で落とす。
            continue
        cfg[name] = p
    names = []
    for b in doc.get('buildPresets', []):
        if b.get('hidden'):
            continue
        bn, cn = b.get('name'), b.get('configurePreset')
        if cn not in cfg:
            continue
        if bn != cn:
            raise SystemExit(
                "build preset '%s' の configurePreset が '%s' で名前が食い違う。\n"
                "  ⇒ 呼び出し側は 1 つの名前で configure と build を回す前提なので止める。"
                % (bn, cn))
        names.append(bn)
    if not names:
        raise SystemExit("ビルド対象の preset が 1 つも見つからない: %s" % path)
    return sorted(names)


def main():
    path = os.environ.get('PRESETS_FILE')
    if not path:
        here = os.path.dirname(os.path.abspath(__file__))
        path = os.path.join(here, '..', 'CMakePresets.json')
    if len(sys.argv) > 1 and sys.argv[1] == '--names':
        for n in buildable(path):
            print(n)
        return
    g = goldens(path)
    if len(sys.argv) > 1:
        want = sys.argv[1]
        if want not in g:
            raise SystemExit("preset が無い: %s（在るのは %s）" % (want, ' '.join(sorted(g))))
        print(g[want])
        return
    for k in sorted(g):
        print(k, g[k])


if __name__ == '__main__':
    main()
