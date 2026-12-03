#!/usr/bin/env bash
#
# scripts/redact_secrets.sh
#
# 採取ログから Wi-Fi の秘密（SSID / PASS / BSSID）を伏字にする。
#
# なぜ要るか:
#   scripts/check_no_secrets.sh は **commit の瞬間に止める**ガードであって、
#   **ログに焼かれること自体は防げない**。実際、実機の採取ログには Wi-Fi 接続時の
#   コンソール出力がそのまま入り、2026-08-05 の調査で現 HEAD の 52 ファイル（SSID）/
#   24 ファイル（BSSID）に残っていることが分かった。
#   ⇒ **採取した瞬間に伏字にする**のが根治である。本スクリプトはそのための道具。
#
#   BSSID は公開の Wi-Fi 測位データベースで**物理位置が引ける**。SSID より危険度が高い。
#
# 使い方:
#   redact_secrets.sh --filter            # stdin -> stdout（採取パイプラインに挟む）
#   redact_secrets.sh --in-place <files>  # ファイルを直接書き換える
#   redact_secrets.sh --check <files>     # 残っていれば非0で終了（値は出さない）
#   redact_secrets.sh --check-repo        # git 管理下の全ファイルを 1 回で検査する
#   redact_secrets.sh --scrub-repo        # git 管理下の全ファイルを 1 回で伏字化する
#   redact_secrets.sh --check-history     # 全履歴の blob を 1 回で検査する（作業ツリーではない）
#   redact_secrets.sh --selftest          # 検査が本当に検査しているかを実演する
#
# `--check` を `xargs` 経由で呼ばないこと。xargs は引数をバッチ分割するので
#   スクリプトが複数回起動し、**「残存」と「残存なし」が同時に出る**（実際に起きた）。
#   リポジトリ全体を見たいときは `--check-repo` / `--scrub-repo` / `--check-history` を使う
#   （自分でファイル／blob の一覧を作るのでバッチ分割が起こらない）。
#
# 本スクリプトは秘密の値そのものを絶対に出力しない（変数名・ファイル名・件数のみ）。
#
# ---------------------------------------------------------------------------
# 検査器は変換器と別実装で書く（2026-08-05。指示書 §10-4）
#
#   2026-08-05 の事故: 伏字化器（sed）も検査器（grep -F）も**そろって大文字小文字を
#   区別していた**。⇒ 綴りが違う残存を伏字化できず、しかも検査器が「残存なし」と
#   報告した（false negative）。**片方の盲点をもう片方が撃てなければ、対照は成立しない。**
#
#   そこで本スクリプトでは 2 つを**別の仕組み**で書く:
#     変換器（--filter / --in-place）: sed の**正規表現置換**（`I` フラグ＋MAC は区切り許容）
#     検査器（--check / --check-*）  : 内容を**正規化**（小文字化。MAC 形の値は区切り除去）して
#                                      から**固定文字列**で探す
#   ⇒ 正規表現の書き損じは検査器に伝播せず、正規化の書き損じは変換器に伝播しない。
#
#   NC（negative control）の撃ち方: `REDACT_NC_NO_CASEFOLD=1` を立てると
#     **修正前の挙動（大文字小文字を区別する・区切りも許容しない）**に戻る。
#     `--selftest` はこれを使って「大文字 fixture に判別力があること」を実演する
#     （落ちなければ、その fixture は修正の有無を区別できていない＝AC が無意味）。
# ---------------------------------------------------------------------------
#
# fail-closed: creds ファイルが無いマシンでは**検査できない**ので、
#   黙って通さず非0で終了する（check_no_secrets.sh と同じ方針）。
#   ただし --filter だけは例外で、**素通しする代わりに stderr へ警告を出す**
#   （採取そのものを止めると、秘密と無関係な run まで落ちるため）。

set -u

CREDS="${WIFI_CREDS:-}"
if [ -z "$CREDS" ]; then
    _root=$(git rev-parse --show-toplevel 2>/dev/null) || _root="$(cd "$(dirname "$0")/.." && pwd -P)"
    CREDS="$_root/esp/boot/wifi_credentials.sh"
fi

VAR_NAMES="WIFI_STA_SSID WIFI_STA_PASS WIFI_STA_BSSID"

#  値を読む。配列に入れるだけで、echo しない。
#
#  KINDS[i] は値の**形**で決まる（変数名では決めない）:
#    mac  … `hh:hh:hh:hh:hh:hh` 形（区切りは : . -）。区切り違い・大小違いを同一視する。
#    text … それ以外。大小違いのみ同一視する。
#  「BSSID だから MAC」ではなく「MAC の形をしているから MAC」で判定する。
#    変数名で決めると、変数を増やしたときに黙って素通りする。
#  ---------------------------------------------------------------------------
#  旧 creds（ローテーション済みの値）を針に足す経路（2026-08-07・P-1）
#
#  なぜ要るか: 本スクリプトは針を**現行 $CREDS からしか作らない**。
#  資格情報をローテーションすると、**流出した旧値が履歴に残っていても
#  「きれい」と報告する**。2026-08-05 の事故はまさにこの形で、
#  「書き換えが対象にした値」を針にして「書き換え自身の主張」を確かめる
#  閉ループだった（20260805-main-review/README.md 訂正1）。
#
#  ⇒ 旧値を**外から**供給できるようにする。旧値を知っているのは人だけであり、
#    repo にも設定にも残っていない。
#
#  書式: 1 行 1 値。# で始まる行と空行は無視。ラベル不要（種類は値の形で判定）。
#  安全:
#    - repo 内のパスは**拒否**する（make_replace_spec.sh:42 と同じ流儀。
#      秘密を repo へ置かせない）。
#    - 値は一切 echo しない（本スクリプト全体の規約）。
#    - 現行 $CREDS が無くても、この経路だけで検査できる。旧値は現行値と
#      独立だからである（記録機でなくても旧値の履歴検査は撃てる）。
EXTRA_NEEDLES="${FMP3_EXTRA_NEEDLES:-}"
if [ -n "$EXTRA_NEEDLES" ]; then
    _rr=$(git rev-parse --show-toplevel 2>/dev/null || true)
    case "$(cd "$(dirname "$EXTRA_NEEDLES")" 2>/dev/null && pwd -P)/$(basename "$EXTRA_NEEDLES")" in
        "${_rr:-/nonexistent}"/*)
            echo "redact_secrets: 拒否 — 針ファイルが repo の中である（秘密を repo へ置かない）" >&2
            exit 1 ;;
    esac
    [ -f "$EXTRA_NEEDLES" ] || {
        echo "redact_secrets: 中止 — 針ファイルが無い: $EXTRA_NEEDLES" >&2; exit 1; }
fi

load_extra_needles() {   # VALUES/TOKENS/KINDS へ追加する（呼び出しは load_values の末尾）
    [ -n "$EXTRA_NEEDLES" ] || return 0
    local line n=0
    while IFS= read -r line || [ -n "$line" ]; do
        line="${line%%#*}"
        line="$(printf '%s' "$line" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
        [ -n "$line" ] || continue
        VALUES+=("$line")
        TOKENS+=("<REDACTED_FORMER>")
        if printf '%s' "$line" | grep -qE '^[0-9A-Fa-f]{2}([-:.][0-9A-Fa-f]{2}){5}$'; then
            KINDS+=("mac")
        else
            KINDS+=("text")
        fi
        n=$((n+1))
    done < "$EXTRA_NEEDLES"
    #  件数だけ報告する（値は出さない）
    echo "redact_secrets: 旧値の針を $n 件追加した（値は表示しない）" >&2
    [ "$n" -gt 0 ]
}

load_values() {
    VALUES=()
    TOKENS=()
    KINDS=()
    #  現行 creds が無くても、旧値の針だけで検査できるようにする。
    #    ただし「現行 creds を検査したつもり」にはさせない——
    #    旧値だけのときはその旨を明示する（fail-closed の趣旨を壊さない）。
    if [ ! -f "$CREDS" ]; then
        if [ -n "$EXTRA_NEEDLES" ]; then
            load_extra_needles || return 1
            echo "redact_secrets: 注意 — 現行 creds が無いので、検査したのは旧値の針のみである" >&2
            return 0
        fi
        return 1
    fi
    local v val
    for v in $VAR_NAMES; do
        val=$(grep -oE "^[[:space:]]*(export[[:space:]]+)?${v}=[\"']?[^\"']*" "$CREDS" 2>/dev/null \
              | head -1 | sed -E "s/^[[:space:]]*(export[[:space:]]+)?${v}=[\"']?//")
        if [ -n "$val" ]; then
            VALUES+=("$val")
            TOKENS+=("<REDACTED_${v#WIFI_STA_}>")
            if printf '%s' "$val" | grep -qE '^[0-9A-Fa-f]{2}([-:.][0-9A-Fa-f]{2}){5}$'; then
                KINDS+=("mac")
            else
                KINDS+=("text")
            fi
        fi
    done
    add_hex_needles
    load_extra_needles || true
    [ "${#VALUES[@]}" -gt 0 ]
}

#  ---------------------------------------------------------------------------
#  16 進ダンプ形の針（2026-08-16 に実際に踏んだ穴の対処）
#  ---------------------------------------------------------------------------
#  段7c で、Wi-Fi の資格情報を含む送信フレームを probe が**生ダンプ**したため、
#  採取ログに秘密が `66 6d 70 33 ...` という **16 進**で焼かれた。
#  本検査器は当時**平文の針しか持っておらず**、`--check-repo` は rc=0 を返した
#  ——**検査を素通りした**（ログは即削除した。probe 側もダンプしないよう直した）。
#
#  ⇒ 平文の値ごとに、**16 進の 2 つの綴り**を針として足す:
#       (a) 空白区切り   `66 6d 70 33 …`（hexdump の既定形。実際に焼かれた形）
#       (b) 連結         `666d7033…`
#  どちらも**リテラル**なので、正規化の射程（MAC の区切り除去など）は変えない。
#  誤検出の恐れは実質無い（12 バイト以上の 16 進列が値と一致する必要がある）。
#
#  **射程の限界（正直に書く）**: 1 バイトずつ改行された形、`0x66,0x6d,…` 形、
#  base64 形は**まだ捕まえられない**。「16 進なら安全」ではなく
#  「よくある 2 形は捕まえる」である。
add_hex_needles() {
    local i v hex spaced n0
    #  `REDACT_NC_NO_HEX=1` は **selftest の対照実験専用**（針を切って
    #  「切ると見逃す」ことを示すためだけに在る）。運用では使わない。
    [ -z "${REDACT_NC_NO_HEX:-}" ] || return 0
    n0=${#VALUES[@]}
    for ((i = 0; i < n0; i++)); do
        [ "${KINDS[$i]}" = "text" ] || continue
        v="${VALUES[$i]}"
        #  4 バイト未満は 16 進にすると短すぎて誤検出源になるので足さない
        [ "${#v}" -ge 4 ] || continue
        hex=$(printf '%s' "$v" | od -An -tx1 -v | tr -d ' \n')
        spaced=$(printf '%s' "$hex" | sed -e 's/../& /g' -e 's/ $//')
        VALUES+=("$spaced"); TOKENS+=("${TOKENS[$i]}"); KINDS+=("text")
        VALUES+=("$hex");    TOKENS+=("${TOKENS[$i]}"); KINDS+=("text")
    done
}

# ---------------------------------------------------------------------------
#  変換器（sed の正規表現置換）
#
#  `I` フラグで大文字小文字を無視する（GNU sed）。
#  MAC 形の値は区切りを `[-:.]` の 0〜1 個として許容する
#    （`aa:bb:…` / `aa-bb-…` / `aabb…` / Cisco の `aabb.ccdd.eeff` を同じ値として畳む）。
#    `[-:.]` の並び順は意図的である: `-` を先頭に置き、`[:`（文字クラス）や
#      `[.`（照合要素）の綴りが**現れないように**してある。
#  空白区切り（`aa bb cc …`）は**入れていない**。検査器側で空白を除去すると
#    無関係な文章が MAC に見えてしまい、検査器と変換器の射程がずれるため。
#    ⇒ **既知の穴**（潜在。実測では該当 0 件）。
# ---------------------------------------------------------------------------
build_sed_args() {
    SED_ARGS=()
    local i esc pat
    for i in "${!VALUES[@]}"; do
        #  sed のメタ文字を無害化する（BSSID の ':' は無害だが一般化しておく）
        esc=$(printf '%s' "${VALUES[$i]}" | sed -e 's/[][\.*^$/&]/\\&/g')
        if [ -n "${REDACT_NC_NO_CASEFOLD:-}" ]; then
            #  NC: 修正前の挙動（大小区別・区切り固定）を再現する
            SED_ARGS+=(-e "s/${esc}/${TOKENS[$i]}/g")
            continue
        fi
        if [ "${KINDS[$i]}" = "mac" ]; then
            pat=$(printf '%s' "${VALUES[$i]}" | tr -d '\-:.' | sed -e 's/../&[-:.]\\{0,1\\}/g' -e 's/\[-:\.\]\\{0,1\\}$//')
            SED_ARGS+=(-e "s/${pat}/${TOKENS[$i]}/gI")
        else
            SED_ARGS+=(-e "s/${esc}/${TOKENS[$i]}/gI")
        fi
    done
}

# ---------------------------------------------------------------------------
#  検査器（変換器と別実装。正規化してから固定文字列で探す）
#
#  needle_for i  … 正規化した探し文字列を stdout へ（値そのものなので呼び出し側で表示しない）
#  normalize i   … stdin の内容を正規化して stdout へ
# ---------------------------------------------------------------------------
needle_for() {
    local i="$1"
    if [ -n "${REDACT_NC_NO_CASEFOLD:-}" ]; then
        printf '%s' "${VALUES[$i]}"; return
    fi
    if [ "${KINDS[$i]}" = "mac" ]; then
        printf '%s' "${VALUES[$i]}" | tr 'A-Z' 'a-z' | tr -d '\-:.'
    else
        printf '%s' "${VALUES[$i]}" | tr 'A-Z' 'a-z'
    fi
}
normalize() {
    local i="$1"
    if [ -n "${REDACT_NC_NO_CASEFOLD:-}" ]; then
        cat; return
    fi
    if [ "${KINDS[$i]}" = "mac" ]; then
        tr 'A-Z' 'a-z' | tr -d '\-:.'
    else
        tr 'A-Z' 'a-z'
    fi
}
#  ファイル 1 本に変数 i が残っているか。0=残っている / 1=残っていない
file_has_secret() {
    local f="$1" i="$2" needle
    needle=$(needle_for "$i")
    if [ "${f##*.}" = "gz" ]; then
        gzip -cd "$f" 2>/dev/null | normalize "$i" | grep -aqF -- "$needle"
    else
        normalize "$i" < "$f" | grep -aqF -- "$needle"
    fi
}

usage() { sed -n '3,30p' "$0" >&2; exit 2; }

MODE="${1:-}"
[ -n "$MODE" ] || usage
shift || true

case "$MODE" in
--filter)
    if ! load_values; then
        echo "redact_secrets: 警告 — creds が無いので伏字化できない（素通しする）: $CREDS" >&2
        exec cat
    fi
    build_sed_args
    exec sed "${SED_ARGS[@]}"
    ;;

--in-place)
    load_values || { echo "redact_secrets: FAIL（黙って通さない）— creds が無い: $CREDS" >&2; exit 1; }
    build_sed_args
    [ $# -gt 0 ] || { echo "redact_secrets: ファイルを指定すること" >&2; exit 2; }
    n_changed=0
    for f in "$@"; do
        [ -f "$f" ] || continue
        if [ "${f##*.}" = "gz" ]; then
            #  中身（伸長後）で比較する。圧縮後のバイトで比べると、
            #    gzip がタイムスタンプ等を書くため**中身が同じでも必ず違う**と判定され、
            #    無関係な .gz を全部書き換えてしまう（実際に 424 ファイルを churn した）。
            plain=$(mktemp); redacted=$(mktemp)
            if gzip -cd "$f" > "$plain" 2>/dev/null; then
                sed "${SED_ARGS[@]}" "$plain" > "$redacted"
                if ! cmp -s "$plain" "$redacted"; then
                    gzip -c "$redacted" > "$f" && n_changed=$((n_changed+1))
                fi
            fi
            rm -f "$plain" "$redacted"
        else
            before=$(cksum < "$f")
            sed -i "${SED_ARGS[@]}" "$f"
            [ "$(cksum < "$f")" != "$before" ] && n_changed=$((n_changed+1))
        fi
    done
    echo "redact_secrets: 伏字化したファイル数=$n_changed / 対象=$#"
    ;;

--check)
    load_values || { echo "redact_secrets: FAIL（黙って通さない）— creds が無い: $CREDS" >&2; exit 1; }
    [ $# -gt 0 ] || { echo "redact_secrets: ファイルを指定すること" >&2; exit 2; }
    #  ファイル 1 本ごとにパイプラインを起こすと、リポジトリ全体（3,000 本超）では
    #    プロセス生成が支配的になり分単位かかる（実測 2 分超）。**検査が遅いと撃たれなくなる**
    #    ので、非 .gz は awk 1 プロセスで走査する。
    #    awk 版も「正規化してから固定文字列（index）で探す」＝**変換器（sed の正規表現置換）
    #      とは別の実装**である。この性質は落とさない。
    _plain=(); _gzs=()
    for f in "$@"; do
        [ -f "$f" ] || continue
        if [ "${f##*.}" = "gz" ]; then _gzs+=("$f"); else _plain+=("$f"); fi
    done
    _fold=1; _strip=0
    [ -n "${REDACT_NC_NO_CASEFOLD:-}" ] && _fold=0

    rc=0
    for i in "${!VALUES[@]}"; do
        #  ラベルは TOKENS[i] から作る（VAR_NAMES への位置インデックスにしない）。
        #    位置で引くと、旧値の針（FMP3_EXTRA_NEEDLES）を足したときに
        #    **無関係な変数名が付く**（順序が違えば入れ替わり、VAR_NAMES の
        #    件数を超えると空になる）。2026-08-07・P-1 で実際に踏んだ。
        varname="${TOKENS[$i]}"; varname="${varname#<REDACTED_}"; varname="${varname%>}"
        needle=$(needle_for "$i")
        _strip=0
        [ "$_fold" = 1 ] && [ "${KINDS[$i]}" = "mac" ] && _strip=1
        hits=0
        if [ "${#_plain[@]}" -gt 0 ]; then
            hits=$(awk -v needle="$needle" -v fold="$_fold" -v strip="$_strip" '
                { line = (fold == 1) ? tolower($0) : $0
                  if (strip == 1) gsub(/[-:.]/, "", line)
                  if (index(line, needle) > 0) hit[FILENAME] = 1 }
                END { n = 0; for (f in hit) n++; print n }
            ' "${_plain[@]}" 2>/dev/null)
            hits=${hits:-0}
        fi
        for f in "${_gzs[@]:-}"; do
            [ -f "$f" ] || continue
            file_has_secret "$f" "$i" && hits=$((hits+1))
        done
        if [ "$hits" -gt 0 ]; then
            echo "redact_secrets: 残存 — 変数 $varname が $hits ファイルに在る" >&2
            rc=1
        fi
    done
    [ "$rc" -eq 0 ] && echo "redact_secrets: 残存なし（対象 $# ファイル）"
    exit $rc
    ;;

--check-repo|--scrub-repo)
    #  ファイル一覧を自分で作る（xargs のバッチ分割で報告が矛盾するのを構造的に防ぐ）
    _root=$(git rev-parse --show-toplevel) || exit 1
    mapfile -d '' -t _files < <(git -C "$_root" ls-files -z)
    [ "${#_files[@]}" -gt 0 ] || { echo "redact_secrets: 追跡ファイルが 0" >&2; exit 1; }
    for i in "${!_files[@]}"; do _files[$i]="$_root/${_files[$i]}"; done
    if [ "$MODE" = "--check-repo" ]; then
        exec "$0" --check "${_files[@]}"
    else
        exec "$0" --in-place "${_files[@]}"
    fi
    ;;

--check-history)
    # -----------------------------------------------------------------------
    #  **履歴**を見る検査（2026-08-05 新設）
    #
    #  なぜ要るか: `--check-repo` は `git ls-files`＝**作業ツリーの現在のファイル**しか
    #  見ない。「HEAD はきれい」と「履歴にも無い」は**別の主張**である。
    #     2026-08-05 の時点で、この道具立てには履歴を見る検査が 1 つも無かった。
    #
    #  2026-08-07 訂正: ここには「公開台本は**全履歴**を push する」と書いてあったが、
    #    **もう真ではない**。公開は節目ごとのスナップショット 1 commit を積む方式へ
    #    変わり、開発側の履歴は公開しない。
    #    ⇒ 本モードの用途は (a) 公開側に既に積まれた過去のスナップショットの検査、
    #      (b) 開発側の衛生検査、の 2 つである。
    #
    #  教訓43: 一覧を自分で作り、`xargs` / `find -exec {} +` で
    #    **検査器を複数回起動しない**。本モードは 1 プロセスで完結する。
    #
    #  出力は件数のみ（値・行内容・blob の中身を出さない）。
    # -----------------------------------------------------------------------
    load_values || { echo "redact_secrets: FAIL（黙って通さない）— creds が無い: $CREDS" >&2; exit 1; }
    _root=$(git rev-parse --show-toplevel 2>/dev/null) \
        || { echo "redact_secrets: FAIL — git リポジトリの中で実行すること" >&2; exit 1; }

    _tmpd=$(mktemp -d); trap 'rm -rf "$_tmpd"' EXIT

    #  到達可能オブジェクトの一覧（自分で作る）→ blob だけに絞る。
    #  rev-list --objects は "<sha> [path]" 形式。path 付きは blob か tree なので
    #  cat-file --batch-check で objecttype を見て確定させる（推測しない）。
    git -C "$_root" rev-list --objects --all > "$_tmpd/objs.raw" \
        || { echo "redact_secrets: FAIL — rev-list に失敗" >&2; exit 1; }
    awk '{print $1}' "$_tmpd/objs.raw" | sort -u \
        | git -C "$_root" cat-file --batch-check='%(objectname) %(objecttype)' \
        | awk '$2=="blob"{print $1}' | sort -u > "$_tmpd/blobs.all"
    #  .gz は伸長して見る必要があるので分離する（パス綴りで判別）
    awk 'NF>1 && $NF ~ /\.gz$/ {print $1}' "$_tmpd/objs.raw" | sort -u > "$_tmpd/blobs.gzcand"
    comm -12 "$_tmpd/blobs.all" "$_tmpd/blobs.gzcand" > "$_tmpd/blobs.gz"
    comm -23 "$_tmpd/blobs.all" "$_tmpd/blobs.gz"    > "$_tmpd/blobs.plain"

    n_all=$(wc -l < "$_tmpd/blobs.all")
    n_gz=$(wc -l < "$_tmpd/blobs.gz")
    n_plain=$(wc -l < "$_tmpd/blobs.plain")
    [ "$n_all" -gt 0 ] || { echo "redact_secrets: FAIL — 到達可能な blob が 0（検査できない）" >&2; exit 1; }
    echo "redact_secrets: 履歴検査 — blob 総数=$n_all（うち .gz=$n_gz / それ以外=$n_plain）"

    rc=0
    for i in "${!VALUES[@]}"; do
        #  ラベルは TOKENS[i] から作る（VAR_NAMES への位置インデックスにしない）。
        #    位置で引くと、旧値の針（FMP3_EXTRA_NEEDLES）を足したときに
        #    **無関係な変数名が付く**（順序が違えば入れ替わり、VAR_NAMES の
        #    件数を超えると空になる）。2026-08-07・P-1 で実際に踏んだ。
        varname="${TOKENS[$i]}"; varname="${varname#<REDACTED_}"; varname="${varname%>}"
        needle=$(needle_for "$i")
        #  (1) 非 .gz: `cat-file --batch` の 1 ストリームを正規化して数える。
        #      ヘッダ行（"<sha> blob <size>"）が混ざるが秘密を含まないので無害。
        nlines=$(git -C "$_root" cat-file --batch < "$_tmpd/blobs.plain" 2>/dev/null \
                 | normalize "$i" | grep -acF -- "$needle") || nlines=0
        #  (2) .gz: 伸長が要るので blob ごとに見る（本数が少ないので許容範囲）
        ngz=0
        while read -r sha; do
            [ -n "$sha" ] || continue
            if git -C "$_root" cat-file blob "$sha" 2>/dev/null | gzip -cd 2>/dev/null \
               | normalize "$i" | grep -aqF -- "$needle"; then ngz=$((ngz+1)); fi
        done < "$_tmpd/blobs.gz"
        if [ "${nlines:-0}" -gt 0 ] || [ "$ngz" -gt 0 ]; then
            #  どの blob かを数える（値は出さない。件数のみ）
            nblob=0
            while read -r sha; do
                [ -n "$sha" ] || continue
                if git -C "$_root" cat-file blob "$sha" 2>/dev/null \
                   | normalize "$i" | grep -aqF -- "$needle"; then nblob=$((nblob+1)); fi
            done < "$_tmpd/blobs.plain"
            echo "redact_secrets: 履歴に残存 — 変数 $varname が blob $((nblob+ngz)) 本に在る（うち .gz=$ngz）" >&2
            rc=1
        fi
    done
    [ "$rc" -eq 0 ] && echo "redact_secrets: 履歴に残存なし（blob $n_all 本を走査）"
    exit $rc
    ;;

--selftest)
    #
    #  これが本スクリプトの中核である。
    #
    #  「grep して 0 件」は**パターンが間違っていても 0 件になる**。
    #  ⇒ 検査が本当に検査していることを、**差が出るはずのケースで差が出る**ことで実演する
    #     （本プロジェクトの規律: always-pass の証明が無い検査は検査ではない）。
    #
    #  3 つ撃つ:
    #    P（positive control）: 秘密を含む fixture を --check が **検出する**
    #    R（redaction）       : --in-place の後に --check が **通る**
    #    N（negative control） : 秘密を含まない fixture が **改変されない**
    #
    load_values || { echo "selftest: FAIL — creds が無い: $CREDS" >&2; exit 1; }
    tmpd=$(mktemp -d); trap 'rm -rf "$tmpd"' EXIT
    fail=0

    #  P: 秘密入り fixture
    for i in "${!VALUES[@]}"; do
        printf 'boot log line\nconnected to %s\ntail\n' "${VALUES[$i]}" > "$tmpd/hit$i.log"
    done
    if "$0" --check "$tmpd"/hit*.log >/dev/null 2>&1; then
        echo "selftest P: FAIL — 秘密入り fixture を検出できていない（検査が壊れている）" >&2
        fail=1
    else
        echo "selftest P: PASS（秘密入り fixture を検出した）"
    fi

    #  R: 伏字化して再検査
    "$0" --in-place "$tmpd"/hit*.log >/dev/null 2>&1
    if "$0" --check "$tmpd"/hit*.log >/dev/null 2>&1; then
        echo "selftest R: PASS（伏字化後は残存なし）"
    else
        echo "selftest R: FAIL — 伏字化しても残っている" >&2
        fail=1
    fi

    #  N: 秘密を含まない fixture は改変されない
    printf 'plain log\nno secret here\n' > "$tmpd/clean.log"
    b=$(cksum < "$tmpd/clean.log")
    "$0" --in-place "$tmpd/clean.log" >/dev/null 2>&1
    if [ "$(cksum < "$tmpd/clean.log")" = "$b" ]; then
        echo "selftest N: PASS（無関係なファイルを書き換えない）"
    else
        echo "selftest N: FAIL — 無関係なファイルを書き換えた" >&2
        fail=1
    fi

    #  gz 経路も P/R を撃つ（実ログは .gz が多い）
    printf 'gz line\n%s\n' "${VALUES[0]}" | gzip -c > "$tmpd/hit.log.gz"
    "$0" --check "$tmpd/hit.log.gz" >/dev/null 2>&1 && { echo "selftest Pgz: FAIL" >&2; fail=1; } \
        || echo "selftest Pgz: PASS（.gz の中の秘密を検出した）"
    "$0" --in-place "$tmpd/hit.log.gz" >/dev/null 2>&1
    "$0" --check "$tmpd/hit.log.gz" >/dev/null 2>&1 && echo "selftest Rgz: PASS（.gz 伏字化後は残存なし）" \
        || { echo "selftest Rgz: FAIL" >&2; fail=1; }

    # -----------------------------------------------------------------------
    #  U 系（2026-08-05 追加）: **綴りの違い**に対する P/R
    #
    #  2026-08-05 の事故そのもの: `nmcli` / OpenOCD / 一部 IDF ログは MAC を
    #  **大文字**で出す。伏字化器も検査器も大小を区別していたので、
    #  **一度も触られず、しかも「残存なし」と報告された**。
    #  ⇒ **この fixture が無ければ、直しても再発を検出できない。**
    # -----------------------------------------------------------------------
    #  **元の綴りと byte 同一の変種は捨てる**。捨てないと U-NC（対照）が意味を失う——
    #    「修正を切っても検出できる」のは修正が効いているからではなく、
    #    その fixture が元の値そのものだからである（実際に 1 回踏んだ）。
    mk_variants() {   # $1=値 $2=種別(mac|text) → 綴り違いを 1 行 1 個で stdout
        local v="$1" k="$2" hex
        {
            printf '%s\n' "$(printf '%s' "$v" | tr 'a-z' 'A-Z')"      # 全部大文字
            printf '%s\n' "$(printf '%s' "$v" | tr 'A-Z' 'a-z')"      # 全部小文字
            if [ "$k" = "mac" ]; then
                hex=$(printf '%s' "$v" | tr -d '\-:.')
                printf '%s\n' "$(printf '%s' "$hex" | tr 'a-z' 'A-Z')"                # 区切り無し・大文字
                printf '%s\n' "$(printf '%s' "$hex" | tr 'A-Z' 'a-z')"                # 区切り無し・小文字
                printf '%s\n' "$(printf '%s' "$hex" | sed 's/../&-/g; s/-$//')"       # ハイフン区切り
                printf '%s\n' "$(printf '%s' "$hex" | sed 's/..../&./g; s/\.$//')"    # Cisco ドット
            fi
        } | grep -vxF -- "$v" | sort -u
    }
    nU=0
    for i in "${!VALUES[@]}"; do
        while IFS= read -r variant; do
            [ -n "$variant" ] || continue
            nU=$((nU+1))
            printf 'log line\nseen %s here\ntail\n' "$variant" > "$tmpd/u$nU.log"
        done < <(mk_variants "${VALUES[$i]}" "${KINDS[$i]}")
    done
    if [ "$nU" -eq 0 ]; then
        echo "selftest U: FAIL — 綴り違い fixture が 1 個も作れていない（検査が空回りしている）" >&2
        fail=1
    else
        if "$0" --check "$tmpd"/u*.log >/dev/null 2>&1; then
            echo "selftest U-P: FAIL — 綴り違い fixture $nU 個を検出できていない" >&2; fail=1
        else
            echo "selftest U-P: PASS（綴り違い fixture $nU 個を検出した）"
        fi
        "$0" --in-place "$tmpd"/u*.log >/dev/null 2>&1
        if "$0" --check "$tmpd"/u*.log >/dev/null 2>&1; then
            echo "selftest U-R: PASS（綴り違いも伏字化された）"
        else
            echo "selftest U-R: FAIL — 綴り違いが伏字化しきれていない" >&2; fail=1
        fi
    fi

    # -----------------------------------------------------------------------
    #  U-NC（negative control）: **修正を取り消すと U-P が落ちること**を実演する。
    #
    #  これが無いと「U-P が PASS した」は**修正のおかげかどうか分からない**
    #  （fixture に判別力が無くても PASS は出る）。
    #  `REDACT_NC_NO_CASEFOLD=1` は 2026-08-05 以前の挙動（大小区別・区切り固定）。
    # -----------------------------------------------------------------------
    nU2=0
    for i in "${!VALUES[@]}"; do
        while IFS= read -r variant; do
            [ -n "$variant" ] || continue
            nU2=$((nU2+1)); printf 'log line\nseen %s here\n' "$variant" > "$tmpd/nc$nU2.log"
        done < <(mk_variants "${VALUES[$i]}" "${KINDS[$i]}")
    done
    if REDACT_NC_NO_CASEFOLD=1 "$0" --check "$tmpd"/nc*.log >/dev/null 2>&1; then
        echo "selftest U-NC: PASS（対照: 修正を切ると綴り違いを見逃す＝fixture に判別力が在る）"
    else
        echo "selftest U-NC: FAIL — 修正を切っても検出できてしまう。" >&2
        echo "                 ⇒ U-P の PASS は修正の効果を示していない（fixture が無力）。" >&2
        fail=1
    fi

    # -----------------------------------------------------------------------
    #  M（near-miss の negative control）: **似ているが等しくない**値を
    #  検出せず・改変しないこと。これが無いと「何でも当たる検査器」でも P が通る。
    # -----------------------------------------------------------------------
    nM=0
    for i in "${!VALUES[@]}"; do
        #  最終文字を別の文字へ差し替える（16 進でも英字でも当たらない値になるよう 'Z'）
        near="${VALUES[$i]%?}Z"
        nM=$((nM+1)); printf 'log line\nseen %s here\n' "$near" > "$tmpd/m$nM.log"
    done
    mb=$(cat "$tmpd"/m*.log | cksum)
    if "$0" --check "$tmpd"/m*.log >/dev/null 2>&1; then
        echo "selftest M-P: PASS（1 文字違いを秘密と誤認しない）"
    else
        echo "selftest M-P: FAIL — 1 文字違いを検出した（検査器が広すぎる）" >&2; fail=1
    fi
    "$0" --in-place "$tmpd"/m*.log >/dev/null 2>&1
    if [ "$(cat "$tmpd"/m*.log | cksum)" = "$mb" ]; then
        echo "selftest M-R: PASS（1 文字違いを書き換えない）"
    else
        echo "selftest M-R: FAIL — 1 文字違いを書き換えた（伏字化器が広すぎる）" >&2; fail=1
    fi

    # -----------------------------------------------------------------------
    #  H（16 進ダンプ形）: 2026-08-16 に**実際に踏んだ**穴の実演。
    #
    #  probe が資格情報つきフレームを生ダンプし、ログに `66 6d 70 …` という
    #  16 進で秘密が焼かれた。当時の検査器は平文の針しか持たず rc=0 を返した
    #  ——**検査を素通りした**。ここでその形を fixture にして、
    #    H-P : 検出できること
    #    H-R : 伏字化できること
    #    H-NC: **針を切ると見逃す**こと（＝ H-P の PASS が対処の効果である証拠）
    #  を実演する。H-NC が無ければ「fixture に判別力が在るか」が分からない。
    # -----------------------------------------------------------------------
    nH=0
    for i in "${!VALUES[@]}"; do
        [ "${KINDS[$i]}" = "text" ] || continue
        #  **16 進の針そのもの**（`add_hex_needles` が足した (a)/(b)）は
        #  fixture にしない——16 進の 16 進を作っても、実際に踏んだ形ではない。
        printf '%s' "${VALUES[$i]}" | grep -qE '^[0-9A-Fa-f]{2}( [0-9A-Fa-f]{2})+$' && continue
        printf '%s' "${VALUES[$i]}" | grep -qE '^([0-9A-Fa-f]{2})+$' && continue
        [ "${#VALUES[$i]}" -ge 4 ] || continue
        hx=$(printf '%s' "${VALUES[$i]}" | od -An -tx1 -v | tr -d ' \n' | sed -e 's/../& /g' -e 's/ $//')
        [ -n "$hx" ] || continue
        nH=$((nH+1))
        printf 'PROBE raw tx n=34\nPROBE raw   03 00 %s 00\n' "$hx" > "$tmpd/h$nH.log"
    done
    if [ "$nH" -eq 0 ]; then
        echo "selftest H: FAIL — 16 進 fixture が 1 個も作れていない（空回り）" >&2; fail=1
    else
        if "$0" --check "$tmpd"/h*.log >/dev/null 2>&1; then
            echo "selftest H-P: FAIL — 16 進 fixture $nH 個を検出できていない" >&2; fail=1
        else
            echo "selftest H-P: PASS（16 進ダンプ形の秘密 $nH 個を検出した）"
        fi
        "$0" --in-place "$tmpd"/h*.log >/dev/null 2>&1
        if "$0" --check "$tmpd"/h*.log >/dev/null 2>&1; then
            echo "selftest H-R: PASS（16 進形も伏字化された）"
        else
            echo "selftest H-R: FAIL — 16 進形が伏字化しきれていない" >&2; fail=1
        fi
        #  H-NC: 針を切ると見逃すこと（対照）
        nH2=0
        for i in "${!VALUES[@]}"; do
            [ "${KINDS[$i]}" = "text" ] || continue
            printf '%s' "${VALUES[$i]}" | grep -qE '^[0-9A-Fa-f]{2}( [0-9A-Fa-f]{2})+$' && continue
            printf '%s' "${VALUES[$i]}" | grep -qE '^([0-9A-Fa-f]{2})+$' && continue
            [ "${#VALUES[$i]}" -ge 4 ] || continue
            hx=$(printf '%s' "${VALUES[$i]}" | od -An -tx1 -v | tr -d ' \n' | sed -e 's/../& /g' -e 's/ $//')
            nH2=$((nH2+1))
            printf 'PROBE raw   03 00 %s 00\n' "$hx" > "$tmpd/hn$nH2.log"
        done
        if REDACT_NC_NO_HEX=1 "$0" --check "$tmpd"/hn*.log >/dev/null 2>&1; then
            echo "selftest H-NC: PASS（対照: 針を切ると 16 進形を見逃す＝fixture に判別力が在る）"
        else
            echo "selftest H-NC: FAIL — 針を切っても検出できてしまう。" >&2
            echo "                 ⇒ H-P の PASS は対処の効果を示していない。" >&2
            fail=1
        fi
    fi

    [ "$fail" -eq 0 ] && echo "selftest: ALL PASS" || echo "selftest: FAIL あり" >&2
    exit $fail
    ;;

*) usage ;;
esac
