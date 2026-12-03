#!/usr/bin/env bash
#
# scripts/audit_capture_traps.sh
#
# 選定を「名前」ではなく「性質」で行う（2026-08-07・P-2）。
#
# 背景: `esp/boot/redact_on_exit.sh` の伏字化トラップは、当初（0-3・2026-08-05）
# 9本の `flash_and_capture_*.sh` にだけ入れられた。対象選定が**ファイル名の
# 接頭辞**で行われ、「採取ログを出すか」という性質で行われなかったため、
# 同じ穴を持つ台本が7本（`flash_seam_s3_esp32.sh` / `flash_seam_s3_lx6_esp32.sh` /
# `uart_capture_timestamped.sh` / `flash_esp32_m5stick.sh` / `flash_esp32_wroverkit.sh` /
# `run_tests_seam_realhw_cmake_lx6.sh` / `run_tests_seam_realhw_cmake_s3_4a58.sh`）
# 取りこぼされていた（このうち `uart_capture_timestamped.sh` は 2026-08-07 の
# レビューが挙げた6本にも含まれていなかった——名前で選ぶと**同じ轍を2回踏む**）。
#
# このプロジェクトは同じ判断を過去に2回正しくやっている:
#   - `creds_embedded` は名前の写しではなく `build.ninja` が生成ヘッダを
#     参照するかで取る（`非公開作業記録/20260804-golden-matrix-baseline/`）。
#   - MAC かどうかは値の形で決める。変数名では決めない
#     （`非公開作業記録/20260805-phase0-redaction/`）。
# ⇒ 本台本は「採取台本」を **構造**で判定する。ファイル名は一切見ない。
#
# 構造の定義（「採取台本」＝伏字化トラップが要る台本）:
#   `esp/boot/*.sh` または `scripts/*.sh`（git 追跡下）のうち、
#     (a) python の `serial.Serial(` 呼び出しを含み、かつ
#     (b) その後 `.read(`（バイト読み取り）を実際に行う
#   もの。(b) を要求するのは、シリアルポートを開くだけで読み取らない台本
#   （例: `esp/boot/rts_reset_only.sh` — リセットパルスのみでUART出力は
#   一切採取しない）を誤検出しないため。
#
#   `非公開作業記録/` 配下は対象外——過去の個別調査の一次記録であり
#   （CLAUDE.md の方針どおり改竄しない）、本プロジェクトの「昇格した
#   台本は `scripts/`（または `esp/boot/`）に置く」という既存の運用
#   （`preset-matrix-run.sh`/`golden_from_presets.py` の 0-8 昇格と同じ経緯）
#   に従い、継続的に使う台本の集合は `esp/boot/` と `scripts/` に限定する。
#
# 判定: 該当する台本が `redact_on_exit` または `redact_secrets` への参照を
# 持たなければ **非0終了**（fail-closed。「走らなかったことを合格にしない」
# — `cmake/a1_dupsym_audit.sh` / `cmake/a1_libmap_audit.sh` と同じ流儀）。
# このファイル自身（redact_on_exit.sh / redact_secrets.sh）は当然自己参照
# しないので、明示的に除外する。
#
# 使い方: bash scripts/audit_capture_traps.sh
#
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
cd "$REPO" || exit 1

#  このファイル自身は「伏字化器」であって「採取台本」ではない（自己参照不要）。
EXEMPT="esp/boot/redact_on_exit.sh scripts/redact_secrets.sh"

is_exempt() {
    local f="$1" e
    for e in $EXEMPT; do
        [ "$f" = "$e" ] && return 0
    done
    return 1
}

missing=0
checked=0
for f in $(git ls-files 'esp/boot/*.sh' 'scripts/*.sh'); do
    is_exempt "$f" && continue
    #  構造判定: serial.Serial( を持ち、かつ実際に .read( する
    grep -q 'serial\.Serial(' "$f" 2>/dev/null || continue
    grep -qE '\.read\(' "$f" 2>/dev/null || continue
    checked=$((checked + 1))
    if grep -qE 'redact_on_exit|redact_secrets' "$f"; then
        echo "[capture-trap-audit] OK    $f"
    else
        echo "[capture-trap-audit] NG  $f  — シリアルを読み取って採取するのに伏字化トラップが無い"
        missing=$((missing + 1))
    fi
done

echo
echo "[capture-trap-audit] 採取台本 $checked 本を検査 / トラップ欠落 $missing 本"
if [ "$checked" -eq 0 ]; then
    echo "[capture-trap-audit] 構造判定に一致する台本が0本——検査ルールが壊れている疑い。fail-closed で止める。"
    exit 1
fi
if [ "$missing" -ne 0 ]; then
    echo "[capture-trap-audit] 不合格: 上記 $missing 本に esp/boot/redact_on_exit.sh の source と trap を追加すること。"
    exit 1
fi
echo "[capture-trap-audit] 合格: 採取台本はすべて伏字化トラップを持つ。"
exit 0
