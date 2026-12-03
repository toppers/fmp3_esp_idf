#!/bin/bash
#
#  A-6: 「リンクされる .a のキュー写像先」監査（2026-08-03・T-5）
#
#  使い方: a1_libmap_audit.sh <NM> <GROUPFILE> <POLICY> <REPO>
#    NM        … xtensa 用 nm のフルパス
#    GROUPFILE … リンク行の追加引数（-L… / -l… / -Wl,…）を 1 行 1 トークンで書いた file
#    POLICY    … 規則ファイル（cmake/a1_libmap_allow.txt）
#    REPO      … リポジトリのルート（診断メッセージ用）
#
#  終了コード: 0=違反なし / 1=違反あり / 2 以上=監査そのものの失敗
#
#  ------------------------------------------------------------------
#  なぜ「リンク直前」なのか（掛け場所が事故と噛み合っていなかった）
#  ------------------------------------------------------------------
#  同じ検査は `esp/boot/build_{sdspi,i2s}_lib_espidf_*.sh` の末尾にも在る。
#  しかしそれは **その .a を作り直したときだけ**走る。
#  ところが実害が出る経路は「**古い .a を使い回した**」である
#  （`非公開作業記録/20260803-lx6-sd-h4/` の H4＝`da1159e`「古い .a でリンクは通るのに
#   H4 が黙って復活する」現行犯）。⇒ **検査が走る時刻と事故の時刻が噛み合っていない。**
#
#  ⇒ 本監査は `cmake/a1_xip_build.cmake` の `link_xip()` から、
#    `a1_dupsym_audit()` の隣で、**毎回のリンクごとに**走る。
#    **「作り直していないから走らなかった」は起こらない。**
#
#  ------------------------------------------------------------------
#  何を見るか
#  ------------------------------------------------------------------
#  ESP-IDF のドライバ（SPI マスタ・SD・I2S）は `m5/compat/freertos/queue.h` を
#  通してキューを使う。そのヘッダは 2026-08-03 の第2段で写像先を
#  **`m5_que_*`（シム所有のリングバッファ＝ISR 安全）へ無条件固定**し、
#  2026-08-15（BL-G-3 段2）に **`esp_shim_ring_*`（同じ性質のシム所有リング。
#  BT 系統・Wi-Fi 系統と同一実装）へ寄せた**（`m5_que_*` は撤去した）。
#  一方 `esp_shim_queue_*` は FMP3 のデータキュー実体で、`trcv_dtq`/`prcv_dtq` は
#  **タスク文脈専用**＝ISR からは必ず E_CTX になり「空」と区別が付かない（H4）。
#
#  ⇒ **リンクされる .a は `esp_shim_queue_*` を参照してはならない**（既定＝禁止）。
#    例外は POLICY に `allow` で **理由つきで**成文化する
#    （`cmake/a1_dupsym_allow.txt` と同じ流儀）。
#  ⇒ 加えて POLICY の `require` で「この .a はこの記号を必ず参照する」を書ける。
#    **「参照が無い」＝写像先が変わった**を捕まえる側（禁止だけでは
#    「キューを1つも使わない .a に化けた」を見逃す）。
#
#  ------------------------------------------------------------------
#  この監査が見ないもの（過大に読まないための明示）
#  ------------------------------------------------------------------
#  - ステージング済みの `.o`（＝リポジトリのソースから今ビルドしたもの）は見ない。
#    そちらは同じソースから毎回コンパイルされるので「古い」状態を持ち得ない。
#    見るのは **事前生成の書庫（`esp/lib/**.a`）と blob 書庫**だけである。
#  - セマフォ（`esp_shim_sem_*`）は**禁止していない**。`m5/compat/freertos/semphr.h`
#    の写像先は現状 `esp_shim_sem_*` のままで、これは別件（T-3 が
#    `esp_shim_sem_take_from_isr` を新設して診断だけ出せるようにした段階）。
#    ここで一緒に禁止すると「今の正しい状態」が落ちるので入れない。
#  - `-lstdc++` / `-lm` / `-lgcc` / `-lc` はツールチェーン既定パスで解決されるので
#    書庫の実体を見ない。ただし**それ以外の未解決 `-l` は fail-closed で落とす**
#    （「解決できなかったから検査しなかった」を合格にしない）。
#
set -u

NM="${1:?usage: a1_libmap_audit.sh <NM> <GROUPFILE> <POLICY> <REPO>}"
GROUPFILE="${2:?}"
POLICY="${3:?}"
REPO="${4:?}"

#  ---- fail-closed の前提点検 ----
if [ ! -x "$NM" ]; then
    echo ".a 写像先監査: nm が実行できない: $NM" >&2
    exit 2
fi
if [ ! -f "$GROUPFILE" ]; then
    echo ".a 写像先監査: リンク群のファイルが無い: $GROUPFILE" >&2
    exit 2
fi
if [ ! -f "$POLICY" ]; then
    echo ".a 写像先監査: 規則ファイルが無い: $POLICY（規則が読めないまま合格にしない）" >&2
    exit 2
fi

#  ツールチェーン既定パスで解決してよい（＝実体を見なくてよい）ライブラリ名。
TOOLCHAIN_LIBS=" stdc++ m gcc c "

#  ---- 規則の読み込み ----
#  allow   <lib basename>          … esp_shim_queue_* 参照を許す書庫
#  require <lib basename> <symbol> … その書庫が必ず持つべき未定義参照
ALLOW=""
REQ_LIB=()
REQ_SYM=()
nrule=0
while IFS= read -r line; do
    line="${line%%#*}"
    set -- $line
    [ $# -eq 0 ] && continue
    case "$1" in
    allow)
        [ $# -ge 2 ] || { echo ".a 写像先監査: 規則の書式誤り: allow に書庫名が無い" >&2; exit 2; }
        ALLOW="$ALLOW $2 "
        nrule=$((nrule+1))
        ;;
    require)
        [ $# -ge 3 ] || { echo ".a 写像先監査: 規則の書式誤り: require <lib> <symbol>" >&2; exit 2; }
        REQ_LIB+=("$2"); REQ_SYM+=("$3")
        nrule=$((nrule+1))
        ;;
    *)
        echo ".a 写像先監査: 未知の規則語 '$1'（allow / require のみ）" >&2
        exit 2
        ;;
    esac
done < "$POLICY"
if [ "$nrule" -eq 0 ]; then
    echo ".a 写像先監査: 規則が 0 件（空の規則ファイルを合格にしない）" >&2
    exit 2
fi

#  ---- リンク群を -L / -l に分解 ----
LDIRS=()
LNAMES=()
while IFS= read -r tok; do
    [ -z "$tok" ] && continue
    case "$tok" in
    -L*) LDIRS+=("${tok#-L}") ;;
    -l*) LNAMES+=("${tok#-l}") ;;
    *)   : ;;   # -Wl,--start-group 等
    esac
done < "$GROUPFILE"

if [ "${#LNAMES[@]}" -eq 0 ]; then
    #  smp 構成は追加ライブラリを持たない（`-lgcc -lc` は a1_xip_build.cmake が
    #    別途付ける）。「監査対象ゼロ」自体は正常だが、**黙って通さず**記録に残す。
    echo ".a 写像先監査: 追加ライブラリ 0 件（この構成には事前生成 .a が無い）"
    exit 0
fi

#  ---- 実体解決 ----
#  `ncand` = ツールチェーン既定ライブラリ（-lstdc++/-lm/…）を除いた「検査すべき -l」の数。
#    これが 0 でないのに書庫を 1 つも解決できなかったら、解決ロジックが壊れている
#    ＝**「対象ゼロ」を合格にしない**（下の判定）。
ARCHIVES=()
nunres=0
ncand=0
for n in "${LNAMES[@]}"; do
    case "$TOOLCHAIN_LIBS" in
    *" $n "*) is_tc=1 ;;
    *)        is_tc=0; ncand=$((ncand+1)) ;;
    esac
    found=""
    for d in "${LDIRS[@]}"; do
        if [ -f "$d/lib$n.a" ]; then found="$d/lib$n.a"; break; fi
    done
    if [ -n "$found" ]; then
        ARCHIVES+=("$found")
    elif [ "$is_tc" -eq 0 ]; then
        echo ".a 写像先監査: -l$n の実体が -L のどこにも無い（検査できないので落とす）" >&2
        printf '    -L: %s\n' "${LDIRS[@]}" >&2
        nunres=$((nunres+1))
    fi
done
[ "$nunres" -gt 0 ] && exit 2

if [ "${#ARCHIVES[@]}" -eq 0 ]; then
    if [ "$ncand" -eq 0 ]; then
        #  -lstdc++ / -lm だけ（例: seam-s3-m5＝素の m5 構成。事前生成 .a を 1 本も使わない）。
        #  これは正常。ただし黙らせず、何件見て何件見なかったのかを出す。
        echo ".a 写像先監査: 事前生成 .a なし（-l ${#LNAMES[@]} 件はすべてツールチェーン既定）"
        exit 0
    fi
    echo ".a 写像先監査: 検査対象の -l が ${ncand} 件あるのに書庫を 1 つも解決できなかった" >&2
    echo "  解決ロジックが壊れた可能性。「対象ゼロ」を合格にしない。" >&2
    exit 2
fi

#  ---- 監査本体 ----
TMP="$(mktemp)" || exit 2
trap 'rm -f "$TMP"' EXIT

bad=0
nchecked=0
for a in "${ARCHIVES[@]}"; do
    bn="$(basename "$a")"
    if ! "$NM" "$a" > "$TMP" 2>/dev/null; then
        echo ".a 写像先監査: nm 失敗: $a" >&2
        exit 2
    fi
    nchecked=$((nchecked+1))
    u="$(awk '$1=="U"{print $2}' "$TMP" | sort -u)"
    hit="$(echo "$u" | grep '^esp_shim_queue_' || true)"
    if [ -n "$hit" ]; then
        case "$ALLOW" in
        *" $bn "*) : ;;   # 成文化された例外
        *)
            echo ".a 写像先監査 FAIL — $a が esp_shim_queue_*（DTQ 実体＝ISR から受信できない）を参照している" >&2
            echo "$hit" | sed 's/^/        /' >&2
            echo "    これは「古い .a を使い回している」ときの見え方である（H4 の再発）。" >&2
            case "$bn" in
            libsdspi.a)
                echo "    ⇒ 直し方: bash esp/boot/build_sdspi_lib_espidf_<chip>.sh を実行して .a を作り直す" >&2
                echo "       （<chip> = esp32s3 か esp32。実体は ${REPO}/esp/lib/sdspi_<chip>_espidf/）" >&2 ;;
            libi2s.a)
                echo "    ⇒ 直し方: bash esp/boot/build_i2s_lib_espidf_esp32s3.sh を実行して .a を作り直す" >&2
                echo "       （実体は ${REPO}/esp/lib/i2s_esp32s3_espidf/）" >&2 ;;
            *)
                echo "    ⇒ この書庫が blob 系統で正当なら ${POLICY} に allow で**理由つきで**書くこと" >&2 ;;
            esac
            bad=1
            ;;
        esac
    fi
done

#  ---- require 規則 ----
nreq_run=0
nreq_skip=0
i=0
while [ "$i" -lt "${#REQ_LIB[@]}" ]; do
    rl="${REQ_LIB[$i]}"; rs="${REQ_SYM[$i]}"
    i=$((i+1))
    target=""
    for a in "${ARCHIVES[@]}"; do
        [ "$(basename "$a")" = "$rl" ] && { target="$a"; break; }
    done
    if [ -z "$target" ]; then
        #  この構成はその書庫をリンクしない＝規則の対象外。黙らせず数えて出す。
        nreq_skip=$((nreq_skip+1))
        continue
    fi
    nreq_run=$((nreq_run+1))
    if ! "$NM" "$target" 2>/dev/null | awk '$1=="U"{print $2}' | sort -u | grep -qx "$rs"; then
        echo ".a 写像先監査 FAIL — $target に $rs への未定義参照が無い" >&2
        echo "    写像先が変わった（または .a が古い）ときの見え方である。" >&2
        case "$rl" in
        libsdspi.a) echo "    ⇒ 直し方: bash esp/boot/build_sdspi_lib_espidf_<chip>.sh で作り直す" >&2 ;;
        libi2s.a)   echo "    ⇒ 直し方: bash esp/boot/build_i2s_lib_espidf_esp32s3.sh で作り直す" >&2 ;;
        esac
        bad=1
    fi
done

echo ".a 写像先監査: 書庫 ${nchecked} 個を検査 / allow 例外 $(echo "$ALLOW" | wc -w) 件 / require 実行 ${nreq_run} 件・対象外 ${nreq_skip} 件"

exit "$bad"
