#!/bin/bash
#
#  フェーズ3 段3-3: 「2 コアで安全な実装を持たないが、この構成では
#  リンクされない」という主張のリンク時 fail-closed 検査（2026-08-06）
#
#  使い方: a1_xcore_notlinked_audit.sh <NM> <ELF> <CONF> <PRC_NUM>
#    NM      … xtensa 用 nm のフルパス
#    ELF     … リンク済みの ELF（.o ではない。下記「なぜ ELF か」）
#    CONF    … cmake/a1_xcore_notlinked.conf（対象記号の唯一の正本）
#    PRC_NUM … この構成のコア数（1 なら主張自体が空なので検査を飛ばす）
#
#  終了コード: 0=検出なし / 1=検出あり / 2以上=監査そのものの失敗
#
#  ------------------------------------------------------------------
#  なぜ .o ではなく ELF を見るのか
#  ------------------------------------------------------------------
#  他の監査（a1_dupsym_audit / a1_spinlock_audit）は .o と .a を見るが、
#  本監査の主張は**リンカが落とすこと**そのものなので、.o を見ると必ず
#  「在る」になって常に FAIL する。測る対象はリンク結果の ELF である。
#
#  ------------------------------------------------------------------
#  本監査の限界（先に書く。走らなかったことを合格にしない）
#  ------------------------------------------------------------------
#  (a) 「ELF に無い」は「呼ばれない」より弱い主張である。always_inline や
#      マクロで完全に展開される実装は、呼ばれていても記号を残さない。
#      本監査がこれまで扱ってきた対象（M5CRIT/M5QUE/ATOMIC64。2026-08-14
#      時点でいずれも実装を安全化して表から外れた）はどれも通常の外部関数
#      （またはコンパイラが出す libgcc 相当の実体）で、呼ばれれば必ず記号が
#      残る——という前提に立っていた。この前提は conf の site 欄に書いた
#      実装形態に依存する。新しく項目を足すときは同じ点検が要る。
#  (b) --gc-sections が効かない設定に変わると、呼ばれていなくても記号が
#      残り得る。その場合 FAIL するが、それは偽陽性ではなく
#      「主張の根拠が消えた」ことの正しい報告である（gc に依存した主張
#      なので、gc が無くなれば主張も無くなる）。
#  (c) PRC_NUM=1 では検査しない。1 コアではこれらの実装は正しいので
#      主張自体が存在しない。ただし**黙って 0 を返さず**、飛ばしたことを
#      標準出力に出す（「検査が走らなかった」と「検査が通った」を
#      区別できるようにする）。
#  (d) 2026-08-14（A-3）: 表が**意図して空**になり得るようになった
#      （M5QUE/ATOMIC64 を実装ごと安全にしたので、「リンクされないから安全」
#      という論法に頼る箇所が 0 になった）。ただし「意図して空」と
#      「conf が壊れて空」を同じ 0 にしてはならないので、前者は conf に
#      `EMPTY|<根拠>` を 1 行置くことを要求する。行が無いまま空なら従来どおり
#      exit 2 で止める（fail-closed を弱めていない）。
#
set -u

NM="${1:?usage: a1_xcore_notlinked_audit.sh <NM> <ELF> <CONF> <PRC_NUM>}"
ELF="${2:?}"
CONF="${3:?}"
PRC_NUM="${4:?}"

#  ---- fail-closed の前提点検 ----
if [ ! -x "$NM" ]; then
    echo "xcore非リンク監査: nm が実行できない: $NM" >&2
    exit 2
fi
if [ ! -f "$CONF" ]; then
    echo "xcore非リンク監査: 正本 conf が無い: $CONF" >&2
    exit 2
fi
case "$PRC_NUM" in
    ''|*[!0-9]*) echo "xcore非リンク監査: PRC_NUM が数値でない: '$PRC_NUM'" >&2; exit 2 ;;
esac

#  ---- 正本 conf を読む（TAG|site|symbols...） ----
TAGS=()
SITES=()
SYMSETS=()
EMPTY_REASON=""
while IFS= read -r line; do
    case "$line" in
        ''|'#'*) continue ;;
        'EMPTY|'*)
            EMPTY_REASON="${line#EMPTY|}"
            if [ -z "$EMPTY_REASON" ]; then
                echo "xcore非リンク監査: EMPTY 宣言に根拠が書かれていない" >&2
                exit 2
            fi
            continue ;;
    esac
    tag="${line%%|*}"
    rest="${line#*|}"
    site="${rest%%|*}"
    syms="${rest#*|}"
    if [ -z "$tag" ] || [ -z "$syms" ] || [ "$rest" = "$line" ]; then
        echo "xcore非リンク監査: conf の書式が壊れている: '$line'" >&2
        exit 2
    fi
    TAGS+=("$tag")
    SITES+=("$site")
    SYMSETS+=("$syms")
done < "$CONF"

if [ "${#TAGS[@]}" -eq 0 ]; then
    if [ -n "$EMPTY_REASON" ]; then
        #  意図して空。飛ばしたことではなく「主張が 1 件も無い」ことを報告する。
        echo "xcore非リンク監査: 系統 0 個（意図して空）: ${EMPTY_REASON}"
        exit 0
    fi
    echo "xcore非リンク監査: conf に項目が 1 つも無い（検査対象ゼロを合格にしない）" >&2
    echo "    意図して空にしたのなら conf へ 'EMPTY|<根拠>' を 1 行置くこと。" >&2
    exit 2
fi

nsym=0
for s in "${SYMSETS[@]}"; do
    for _ in $s; do nsym=$((nsym+1)); done
done
if [ "$nsym" -eq 0 ]; then
    echo "xcore非リンク監査: 記号が 1 つも無い（検査対象ゼロを合格にしない）" >&2
    exit 2
fi

#  ---- 1 コアなら主張が無い。飛ばしたことを明示して 0 ----
if [ "$PRC_NUM" -lt 2 ]; then
    echo "xcore非リンク監査: SKIP（PRC_NUM=${PRC_NUM}。1 コアでは対象実装は正しく、非リンクの主張自体が無い）"
    exit 0
fi

if [ ! -f "$ELF" ]; then
    echo "xcore非リンク監査: ELF が無い: $ELF" >&2
    exit 2
fi

TMP="$(mktemp)" || exit 2
trap 'rm -f "$TMP"' EXIT

if ! "$NM" -a "$ELF" > "$TMP" 2>/dev/null; then
    echo "xcore非リンク監査: nm 失敗: $ELF" >&2
    exit 2
fi
if [ ! -s "$TMP" ]; then
    echo "xcore非リンク監査: nm の出力が空（検査対象ゼロを合格にしない）: $ELF" >&2
    exit 2
fi

bad=0
i=0
while [ "$i" -lt "${#TAGS[@]}" ]; do
    tag="${TAGS[$i]}"
    site="${SITES[$i]}"
    for sym in ${SYMSETS[$i]}; do
        hit="$(awk -v s="$sym" '$NF==s{print}' "$TMP")"
        if [ -n "$hit" ]; then
            echo "xcore非リンク監査 FAIL — ${tag}: '${sym}' が ELF に在る" >&2
            echo "$hit" | sed 's/^/        /' >&2
            echo "    主張元: ${site}" >&2
            echo "    この構成では露出しないという前提が崩れた。" >&2
            echo "    #error を黙らせたまま先へ進めてはならない——" >&2
            echo "    安全な 2 コア実装を書くか、呼び出しを消すこと。" >&2
            bad=1
        fi
    done
    i=$((i+1))
done

echo "xcore非リンク監査: PRC_NUM=${PRC_NUM} / 系統 ${#TAGS[@]} 個・記号 ${nsym} 個を ELF で検査 / 検出 ${bad} 件系統"

exit "$bad"
