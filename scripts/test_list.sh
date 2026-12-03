#!/usr/bin/env bash
#
# QEMU 機能テストの対象一覧を出す（唯一の定義）。1 行 1 件。
#
# なぜ要るか（Q2 (a)昇格 条件4）:
#   件数は「文書に書いた宣言」だった。宣言は腐る——2026-08-04 に 53 で 3 文書を
#   統一したのに、翌日 pin 更新が test_*.c を 8 本持ち込んで 61 になり、
#   3 文書が再び三様に乖離した。docs/status.md は今「この数字を信じず数え直せ」と
#   書いて逃げているが、それは生成物ではない。
#
#   ⇒ 対象一覧をここに 1 本化し、
#        - 実際に走らせる scripts/run_tests_cmake.sh
#        - 件数を知りたい文書・人
#      の**両方が同じ定義を読む**ようにする。これで「走る集合」と「数える集合」が
#      構造的にずれない（別々に書くとずれる、というのが本プロジェクトの規則2）。
#
# 使い方:
#   bash scripts/test_list.sh            # 対象名を 1 行 1 件
#   bash scripts/test_list.sh | wc -l    # 件数（これが正本。文書に数を書かない）
#
# 環境変数:
#   FMP3_CORE_TEST_DIR / FMP3_OVR_TEST_DIR … 既定を上書きする（fixture 用）。
#     AC でこれを使い、「集合が変われば数も変わる」ことを実演する。
set -u
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)

CORE_DIR="${FMP3_CORE_TEST_DIR:-$REPO/fmp3/fmp3_core/test}"
OVR_DIR="${FMP3_OVR_TEST_DIR:-$REPO/fmp3/test_ovr}"

#  fail-closed: 対象ディレクトリが無ければ黙って 0 件を返さない。
#    （0 件を「テストが無い」と読ませない。壊れた検査も成功と同じ顔をする）
[ -d "$CORE_DIR" ] || { echo "test_list: 中止 — 対象が無い: $CORE_DIR" >&2; exit 1; }

#  fmp3_core 側。test_dlynse は除く（run_tests_cmake.sh が従来から除いている）。
#  理由: 動的生成 API の遅延テストで QEMU では時間がかかりすぎるため
#    （除外の是非は本スクリプトの守備範囲ではない。既存の運用をそのまま 1 本化する）。
( cd "$CORE_DIR" && ls test_*.c 2>/dev/null | sed 's/\.c$//' | grep -v '^test_dlynse$' )

#  ターゲット側の上書きテスト（無くてもよい）。
if [ -d "$OVR_DIR" ]; then
    ( cd "$OVR_DIR" && ls test_*.c 2>/dev/null | sed 's/\.c$//' )
fi
