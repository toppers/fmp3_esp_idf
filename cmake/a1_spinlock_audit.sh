#!/bin/bash
#
#  フェーズ1 1-4: `spinlock_acquire`/`spinlock_release` 非リンクの
#  リンク時 fail-closed 検査（2026-08-06）
#
#  使い方: a1_spinlock_audit.sh <NM> <OBJDIR> <GROUPFILE>
#    NM        … xtensa 用 nm のフルパス
#    OBJDIR    … a1_xip_build.cmake がステージングした objs/（a1_dupsym_audit と同じ）
#    GROUPFILE … リンク行の追加引数（-L… / -l… / -Wl,…）を1行1トークンで書いたfile
#                （a1_libmap_audit と同じ形式。空でもよい＝追加 .a の無い構成）
#
#  終了コード: 0=検出なし / 1=検出あり / 2以上=監査そのものの失敗
#
#  ------------------------------------------------------------------
#  なぜ要るか
#  ------------------------------------------------------------------
#  `esp/bt/bt_shim.c`（段20の2段CAS、`:256-300`）のunlockは owner を `0` へ
#  正規化する。これが安全に成立する条件は「`0xB33FFFFF`
#  （ESP-IDFの`SPINLOCK_FREE`＝`esp-idf/components/esp_hw_support/include/
#  spinlock.h`）をfreeとして読む側が居ない」ことだけである。IDFの`spinlock_t`は
#  owner に生のコアID（0/1）を入れる設計であり、**IDF側の`spinlock_acquire`/
#  `spinlock_release`が実際にリンクへ混ざると両方向に壊れる**
#  （IDFが書いた owner=0 を我々は free と読み、我々が書いた owner=1/2 を
#  IDFはコア1所有と読む）。現状は「grep実測0件」であって**強制されていない**
#  ため、リンク直前で機械的に確認する。
#
#  ------------------------------------------------------------------
#  測定器自身の限界（2026-08-06 実測・先に確かめた）
#  ------------------------------------------------------------------
#  `spinlock_acquire`/`spinlock_release` は `spinlock.h` で
#  `static inline __attribute__((always_inline))` 定義されており、
#  実際に compile_commands.json の実フラグで呼び出しコードを -O2/-O0 双方で
#  コンパイルして nm -a で確認したところ、**シンボルとして一切現れない**
#  （常に呼出し元へ完全インライン化される。-O0でも always_inline は
#  最適化レベル非依存で強制される）。加えて本リポジトリのどの構成にも
#  `CONFIG_SMP` を定義する箇所が無い（grep実測0件）ため、
#  `spinlock.h` の実装は常に `CONFIG_ESP_SYSTEM_SINGLE_CORE_MODE=1` 分岐
#  （`return true` の no-op）を通る——**たとえ将来どこかの.cが誤って
#  `spinlock_acquire()`を呼んでも、現在の設定では危険な分岐自体が
#  生成されない**。
#
#  ⇒ 本監査は「ソースコード中の関数呼び出しが安全にインライン化された
#  ケース」は原理的に検出できない（検出対象がそもそも影を残さない）。
#  本監査が実際に捕まえられるのは
#    (a) 事前生成の.a／blob（Espressif配布・自前ビルド問わず）が
#        非インラインの実体（定義または未定義参照）を持ち込むケース
#        （2026-08-06実測: esp-idf/・esp/lib/ 配下の全.aを走査し0件を確認済み。
#        今後.aを追加・更新したときに紛れ込む可能性への備え）、
#    (b) 将来誰かがアドレスを取る・`-fno-builtin`相当で明示的に非インライン化する
#        等でシンボルが実体化するケース
#  だけである。「常時no-opだから安全」は現在の`CONFIG_SMP`未定義という
#  前提に依存しており、その前提が崩れたときの防御はこの監査ではなく
#  別途`CONFIG_SMP`定義箇所そのものを監視する仕組みが要る（本監査の対象外）。
#
#  ------------------------------------------------------------------
#  許容リストを設けない理由
#  ------------------------------------------------------------------
#  `a1_dupsym_audit`/`a1_libmap_audit` と異なり、本監査には正当な例外が
#  存在しない（IDFの`spinlock_acquire`/`release`を実際に使うなら、
#  `bt_shim.c`の2段CAS設計そのものをIDF方式と互換にする設計変更が要る。
#  それは本監査の許容リストで済ませてよい話ではない）。検出＝即fail。
#
set -u

NM="${1:?usage: a1_spinlock_audit.sh <NM> <OBJDIR> <GROUPFILE>}"
OBJDIR="${2:?}"
GROUPFILE="${3:?}"

#  ---- fail-closed の前提点検 ----
if [ ! -x "$NM" ]; then
    echo "spinlock非リンク監査: nm が実行できない: $NM" >&2
    exit 2
fi
if [ ! -d "$OBJDIR" ]; then
    echo "spinlock非リンク監査: OBJDIR が無い: $OBJDIR" >&2
    exit 2
fi
if [ ! -f "$GROUPFILE" ]; then
    echo "spinlock非リンク監査: GROUPFILE が無い: $GROUPFILE" >&2
    exit 2
fi

cd "$OBJDIR" || exit 2
shopt -s nullglob
objs=(*.o)
if [ "${#objs[@]}" -eq 0 ]; then
    echo "spinlock非リンク監査: $OBJDIR に .o が1つも無い（検査対象ゼロを合格にしない）" >&2
    exit 2
fi

TMP="$(mktemp)" || exit 2
trap 'rm -f "$TMP"' EXIT

bad=0
nobj_checked=0

#  ---- (1) ステージング済み .o 全体を検査（型を問わず名前一致で拾う）----
for o in "${objs[@]}"; do
    if ! "$NM" -a "$o" > "$TMP" 2>/dev/null; then
        echo "spinlock非リンク監査: nm 失敗: $o" >&2
        exit 2
    fi
    nobj_checked=$((nobj_checked+1))
    hit="$(awk '$NF=="spinlock_acquire" || $NF=="spinlock_release"{print}' "$TMP")"
    if [ -n "$hit" ]; then
        echo "spinlock非リンク監査 FAIL — $o が spinlock_acquire/release を含む:" >&2
        echo "$hit" | sed 's/^/        /' >&2
        bad=1
    fi
done

#  ---- (2) リンクされる事前生成 .a を検査（a1_libmap_audit と同じ解決手順）----
TOOLCHAIN_LIBS=" stdc++ m gcc c "
LDIRS=()
LNAMES=()
while IFS= read -r tok; do
    [ -z "$tok" ] && continue
    case "$tok" in
    -L*) LDIRS+=("${tok#-L}") ;;
    -l*) LNAMES+=("${tok#-l}") ;;
    *)   : ;;
    esac
done < "$GROUPFILE"

narch_checked=0
for n in "${LNAMES[@]}"; do
    case "$TOOLCHAIN_LIBS" in
    *" $n "*) continue ;;   # ツールチェーン既定は対象外（a1_libmap_audit が別途検査）
    esac
    found=""
    for d in "${LDIRS[@]}"; do
        if [ -f "$d/lib$n.a" ]; then found="$d/lib$n.a"; break; fi
    done
    [ -z "$found" ] && continue   # 実体解決の当否は a1_libmap_audit の責務
    if ! "$NM" "$found" > "$TMP" 2>/dev/null; then
        echo "spinlock非リンク監査: nm 失敗: $found" >&2
        exit 2
    fi
    narch_checked=$((narch_checked+1))
    hit="$(awk '$NF=="spinlock_acquire" || $NF=="spinlock_release"{print}' "$TMP")"
    if [ -n "$hit" ]; then
        echo "spinlock非リンク監査 FAIL — $found が spinlock_acquire/release を含む:" >&2
        echo "$hit" | sed 's/^/        /' >&2
        echo "    esp/bt/bt_shim.c の2段CAS（owner=0への正規化）の前提が崩れる。" >&2
        bad=1
    fi
done

echo "spinlock非リンク監査: .o=${nobj_checked} 個 / 事前生成.a=${narch_checked} 個 を検査 / 検出 ${bad} 件系統"

exit "$bad"
