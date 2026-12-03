#!/usr/bin/env bash
#
# esp/boot/redact_on_exit.sh   ——  採取台本 9 本が共有する「伏字化の EXIT ガード」
#
# これは **source される**（実行されない）。台本の冒頭で読み込むこと。
#
# ---------------------------------------------------------------------------
# なぜ在るか（2026-08-05）
#
# 9 本の採取台本は、こう書いていた:
#
#   trap '… bash "$(git rev-parse --show-toplevel 2>/dev/null)/scripts/redact_secrets.sh" \
#         --in-place "$OUT" >/dev/null 2>&1 || true' EXIT
#
# これは **fail-open** である。壊れ方が 2 つある:
#
#   (i)  `git rev-parse --show-toplevel` が失敗すると（repo 外・git 不在・submodule 内・
#        `GIT_DIR` 汚染）パスが `/scripts/redact_secrets.sh` になり `bash` が失敗する。
#        → `|| true` が飲む。
#   (ii) `redact_secrets.sh` 自身が非 0（creds が無い等）でも `2>&1 >/dev/null` が
#        診断を捨て、`|| true` が飲む。
#
#   ⇒ **SSID / PASS / BSSID を含む生ログがそのまま残り、警告も出ない。**
#      本リポジトリの中心的な規律「**検査が走らなかったことを合格にしない**」
#      （`cmake/a1_dupsym_audit.sh:40`・`cmake/a1_libmap_audit.sh:73`・`CMakeLists.txt:299`）
#      への正面からの違反である。BSSID は物理位置が引けるので影響は不可逆。
#
# 併せて、3 本（psram / s6c / sio）は
#     find … -exec bash redact_secrets.sh --in-place {} +
#   を使っていた。これは **教訓43 が名指しで禁じた呼び方**である
#   （`xargs` 相当のバッチ分割で検査器が複数回起動し、「残存」と「残存なし」が同時に出た）。
#   `redact_secrets.sh:--check-repo` は `mapfile` で一覧を自分で作って構造的に排除したのに、
#   その教訓の後に作った台本が**外側で再導入していた**。
#   ⇒ 本ファイルでは `find … -print0` で**一覧だけ**作り、検査器は **1 回**だけ起動する。
#
# ---------------------------------------------------------------------------
# 使い方
#
#   .  "$(dirname "${BASH_SOURCE[0]}")/redact_on_exit.sh"   # 解決不能ならここで exit する
#   trap 'redact_on_exit' EXIT
#
#   対象は EXIT の時点で以下の順に決まる（**トラップ時に評価する**ので、
#   台本のどこで OUT/OUTDIR を代入しても効く）:
#       REDACT_ON_EXIT_FILE  ← 無ければ $OUT
#       REDACT_ON_EXIT_DIR   ← 無ければ $OUTDIR
#
# 失敗したときの振る舞い（fail-closed）:
#   1. 標準エラーに**大書**する（握り潰さない）
#   2. 対象ファイルを `<name>.UNREDACTED` へ**改名して隔離**する
#      （消さないのは、採取そのものをやり直せなくするのが害の方が大きいため。
#        名前で「伏字化されていない」と分かる状態にする）
#   3. 台本の終了コードを非 0 にする（元が 0 なら 91）
# ---------------------------------------------------------------------------

#  repo root を **1 度だけ・source 時に**解決する。解決できなければ採取を始めない。
#    `git rev-parse` に頼らない: この台本の位置から辿る方が壊れにくいし、
#    git が無い／repo 外という失敗モードそのものを消せる。
REDACT_REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)" || {
    echo "redact_on_exit: FAIL — repo root を解決できない。採取を始めない。" >&2
    exit 1
}
REDACT_SH="${REDACT_SH:-$REDACT_REPO_ROOT/scripts/redact_secrets.sh}"
if [ ! -f "$REDACT_SH" ]; then
    echo "redact_on_exit: FAIL — 伏字化器が無い: $REDACT_SH" >&2
    echo "redact_on_exit: 伏字化できないまま採取すると生ログに秘密が焼かれる。採取を始めない。" >&2
    exit 1
fi

#  隔離（値は出さない。パスと件数のみ）
_redact_quarantine() {
    local why="$1"; shift
    echo "" >&2
    echo "################################################################" >&2
    echo "## redact_on_exit: 伏字化に失敗した — $why" >&2
    echo "## 採取ログに Wi-Fi の SSID/PASS/BSSID が**平文で残っている可能性**がある。" >&2
    echo "## 対象を .UNREDACTED へ隔離した。commit しないこと。" >&2
    echo "################################################################" >&2
    local f n=0
    for f in "$@"; do
        [ -f "$f" ] || continue
        if mv -f -- "$f" "$f.UNREDACTED"; then n=$((n+1)); fi
    done
    echo "## 隔離した件数: $n" >&2
    echo "" >&2
}

redact_on_exit() {
    local rc0=$?
    local target_file="${REDACT_ON_EXIT_FILE:-${OUT:-}}"
    local target_dir="${REDACT_ON_EXIT_DIR:-${OUTDIR:-}}"
    local -a files=()

    if [ -n "$target_file" ] && [ -f "$target_file" ]; then
        files+=("$target_file")
    fi
    if [ -n "$target_dir" ] && [ -d "$target_dir" ]; then
        #  一覧を作るだけ。検査器は起動しない（教訓43）。
        local f
        while IFS= read -r -d '' f; do files+=("$f"); done < <(
            find "$target_dir" -type f \( -name '*.log' -o -name '*.txt' -o -name '*.log.gz' \) -print0
        )
    fi

    if [ "${#files[@]}" -eq 0 ]; then
        #  採取物が無い＝伏字化する対象が無い。これは fail-open ではない
        #  （漏れる中身が存在しない）。黙らずに 1 行だけ言う。
        echo "redact_on_exit: 採取物が無いので伏字化の対象なし。" >&2
        return $rc0
    fi

    #  検査器は 1 回だけ起動する（一覧はこちらで作った）。診断は捨てない。
    #
    #  失敗時は `return` ではなく **`exit`** する。
    #    EXIT トラップの中で `return` しても**台本の終了コードは変わらない**
    #    （＝失敗が呼び出し側から見えない。self-test の C-NC1 が実際にこれを摘発した）。
    if ! bash "$REDACT_SH" --in-place "${files[@]}"; then
        _redact_quarantine "伏字化器が非 0 で終了した（rc≠0）" "${files[@]}"
        [ "$rc0" -ne 0 ] && exit $rc0
        exit 91
    fi

    #  伏字化したと言うだけでは足りない。**別実装の検査器**で残存を見る。
    if ! bash "$REDACT_SH" --check "${files[@]}"; then
        _redact_quarantine "伏字化の後も秘密が残存している" "${files[@]}"
        [ "$rc0" -ne 0 ] && exit $rc0
        exit 92
    fi

    return $rc0
}
