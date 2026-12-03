#!/usr/bin/env bash
#
# scripts/make_replace_spec.sh
#
# git-filter-repo の --replace-text に渡す置換規則を、
# esp/boot/wifi_credentials.sh（git 管理外）から生成する。
#
# 出力ファイルには秘密の値そのものが入る。**リポジトリの中へ置かないこと。**
#   引数で repo 外のパスを指定させる（既定値を持たせない＝うっかり repo 内へ書けない）。
# 本スクリプト自身は値を表示しない（行数のみ）。
#
# 使い方: make_replace_spec.sh <出力先パス（repo 外）>
#
# ---------------------------------------------------------------------------
# 2026-08-05: **リテラル形式をやめて `regex:(?i)` 形式にした。**
#
#   それまでは `<値>==><REDACTED_X>` という**リテラル・大文字小文字区別**形式を出していた。
#   creds の綴りが小文字（あるいは特定の綴り）なので、`nmcli` / OpenOCD / 一部 IDF ログが
#   出す**別の綴り（大文字 MAC など）が一度も置換されなかった**。
#   しかも検査器（redact_secrets.sh / check_no_secrets.sh）が同じ盲点を共有していたので
#   **「残存なし」と報告された**（false negative）。
#
#   ⇒ 本スクリプトは
#        - すべての値について `regex:(?i)…`（大文字小文字を無視）
#        - MAC 形の値については**区切り非依存**（`[-:.]?`）
#      を出す。git-filter-repo の `--replace-text` は `regex:` 接頭辞で Python 正規表現を受ける。
#
#   正規表現エスケープは Python の `re.escape` に任せる（自前の sed エスケープは漏れる）。
#     filter-repo 自体が Python なので、追加依存にはならない。
#
#   **このスクリプトの出力は「履歴書き換え」専用**である。作業ツリーの伏字化は
#     `redact_secrets.sh --scrub-repo`（別実装）が行う。
# ---------------------------------------------------------------------------

set -u

OUT="${1:-}"
[ -n "$OUT" ] || { echo "使い方: $0 <出力先パス（repo 外）>" >&2; exit 2; }

REPO_ROOT=$(git rev-parse --show-toplevel) || exit 1
case "$(readlink -f "$OUT")" in
    "$REPO_ROOT"/*) echo "拒否: 出力先が repo の中である（秘密を repo へ書かない）" >&2; exit 1 ;;
esac

CREDS="$REPO_ROOT/esp/boot/wifi_credentials.sh"
[ -f "$CREDS" ] || { echo "FAIL（黙って通さない）— creds が無い: $CREDS" >&2; exit 1; }

command -v python3 >/dev/null 2>&1 || { echo "FAIL — python3 が要る（re.escape に使う）" >&2; exit 1; }

umask 077
: > "$OUT"
n=0
for v in WIFI_STA_SSID WIFI_STA_PASS WIFI_STA_BSSID; do
    val=$(grep -oE "^[[:space:]]*(export[[:space:]]+)?${v}=[\"']?[^\"']*" "$CREDS" \
          | head -1 | sed -E "s/^[[:space:]]*(export[[:space:]]+)?${v}=[\"']?//")
    [ -n "$val" ] || continue
    #  値は環境変数で渡す（コマンドライン引数だと ps に出る）。python3 も表示しない。
    #  MAC 形（hh:hh:hh:hh:hh:hh／区切りは : . -）は**値の形**で判定する。変数名では決めない。
    VAL="$val" TOK="<REDACTED_${v#WIFI_STA_}>" python3 - >> "$OUT" <<'PY'
import os, re, sys
val = os.environ["VAL"]; tok = os.environ["TOK"]
if re.fullmatch(r'[0-9A-Fa-f]{2}([-:.][0-9A-Fa-f]{2}){5}', val):
    hexs = re.sub(r'[-:.]', '', val)
    pat  = '[-:.]?'.join(hexs[i:i+2] for i in range(0, 12, 2))
else:
    pat  = re.escape(val)
sys.stdout.write('regex:(?i)%s==>%s\n' % (pat, tok))
PY
    n=$((n+1))
done

[ "$n" -gt 0 ] || { echo "FAIL — 置換規則が 1 行も作れなかった" >&2; exit 1; }

#  形式の自己検査（fail-closed）: 全行が `regex:(?i)` で始まり `==><REDACTED_` を含むこと。
#    ここで通さないと、リテラル形式へ黙って退行しても誰も気付かない。
bad=$(grep -cv '^regex:(?i).*==><REDACTED_[A-Z]*>$' "$OUT" || true)
[ "${bad:-0}" -eq 0 ] || { echo "FAIL — 期待した形式でない行が $bad 行ある（値は表示しない）" >&2; exit 1; }

echo "置換規則を書いた: $OUT（$n 行・すべて regex:(?i) 形式。値は表示しない）"
