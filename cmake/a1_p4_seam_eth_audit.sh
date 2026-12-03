#!/bin/bash
#  段 E-seam: seam 版 Ethernet のリンク結果を機械で照合する（fail-closed）
#  ============================================================================
#  正本の表は `cmake/a1_p4_seam_eth.conf`（＝ AC §2 と 1 対 1）。
#
#  **この台本が守るもの（＝「ビルドが通った」では見えない失敗）**:
#   (a) 自前で供給するはずの記号を、いつの間にか IDF 側が供給していないか
#   (b) `esp_intr_*` を誤って `--wrap` してしまい、C-1 のシムが
#       実利用者を失っていないか（**リンクは通る。実機で割込みが来ないだけ**）
#   (c) cfg pass3 用の weak スタブ（`idf_link_stubs.c`）が最終 ELF に採用されて
#       いないか（**採用されると全部が失敗値を返すのに、ログには何も出ない**）
#   (d) IDF のシステム層（FreeRTOS・heap・esp_system）が紛れ込んでいないか
#   (e) `__real_*` の未解決が残っていないか
#
#  **検査できないときは通さない**（rc=2）。「全部一致」は比較器が壊れていても
#  得られるので、対象が見つからない・表が空、といった状態を成功にしない。
#
#  使い方:
#    bash cmake/a1_p4_seam_eth_audit.sh <build-dir>
#      例: bash cmake/a1_p4_seam_eth_audit.sh build/p4-seam-eth
#  環境変数:
#    NM   … 既定 riscv32-esp-elf-nm
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
CONF="$REPO/cmake/a1_p4_seam_eth.conf"
CMK="$REPO/cmake/a1_p4_stage1.cmake"
NM="${NM:-riscv32-esp-elf-nm}"
BD="${1:-}"

say()  { echo "[p4-seam-eth-audit] $*"; }
die2() { echo "[p4-seam-eth-audit] 検査できない: $*" >&2; exit 2; }
ng=0
bad()  { echo "[p4-seam-eth-audit] NG: $*" >&2; ng=$((ng+1)); }

[ -n "$BD" ]     || die2 "ビルドディレクトリを指定すること"
[ -d "$BD" ]     || die2 "ビルドディレクトリが無い: $BD"
[ -f "$CONF" ]   || die2 "正本の表が無い: $CONF"
command -v "$NM" >/dev/null || die2 "$NM が無い（PATH に riscv32-esp-elf を通すこと）"

ELF="$BD/fmp3/fmp3_core/fmp"
[ -f "$ELF" ] || die2 "ELF が無い: $ELF （先にビルドすること）"

OBJDIR="$BD/fmp3/fmp3_core/CMakeFiles/fmp.dir"
[ -d "$OBJDIR" ] || die2 "obj ディレクトリが無い: $OBJDIR"

TMP="$(mktemp -d)" || die2 "mktemp"
trap 'rm -rf "$TMP"' EXIT

#  ---- 表を読む（空なら検査できない）----
grep -vE '^\s*(#|$)' "$CONF" > "$TMP/conf" || true
n_conf=$(wc -l < "$TMP/conf")
[ "$n_conf" -ge 40 ] || die2 "表が小さすぎる（$n_conf 行）。$CONF が壊れていないか"

#  ---- 最終 ELF の定義集合 / 未定義集合 ----
"$NM" --defined-only "$ELF" | awk '{print $3}' | sort -u > "$TMP/elf_def" \
    || die2 "nm に失敗: $ELF"
"$NM" -u "$ELF" | awk '{print $2}' | sort -u > "$TMP/elf_undef"
[ -s "$TMP/elf_def" ] || die2 "ELF の定義集合が空。nm の使い方が壊れている"

#  ---- p4shim の obj 群の定義集合（**どこが供給しているか**を見るため）----
find "$OBJDIR" -path '*p4shim*' -name '*.obj' > "$TMP/shimobjs"
n_shimobj=$(wc -l < "$TMP/shimobjs")
[ "$n_shimobj" -ge 5 ] || die2 "p4shim の obj が $n_shimobj 個しか無い（6 本あるはず）"
# shellcheck disable=SC2046
"$NM" --defined-only $(cat "$TMP/shimobjs") | awk '{print $3}' | sort -u > "$TMP/shim_def"

#  ---- C-1 シムの obj の定義集合 ----
CLICOBJ="$(find "$OBJDIR" -name 'esp_shim_intr_clic.c.obj' | head -1)"
[ -n "$CLICOBJ" ] || die2 "C-1 シムの obj が無い（-DA1_P4_CLIC_INTR=ON でビルドしたか）"
"$NM" --defined-only "$CLICOBJ" | awk '{print $3}' | sort -u > "$TMP/clic_def"

#  ---- CMake 側の --wrap 一覧を現物から抽出（二重管理の検出）----
sed -n '/set(A1_P4_SEAM_ETH_WRAP_SYMS/,/)/p' "$CMK" \
    | sed 's/set(A1_P4_SEAM_ETH_WRAP_SYMS//; s/)//' \
    | tr -s ' \n' '\n' | grep -E '^[a-zA-Z_][a-zA-Z0-9_]*$' | sort -u > "$TMP/cmake_wrap"
n_cw=$(wc -l < "$TMP/cmake_wrap")
[ "$n_cw" -ge 5 ] || die2 "CMake から --wrap 一覧を抽出できなかった（$n_cw 件）"

n_shim=0; n_live=0; n_gced=0; n_clic=0; n_wrap=0; n_nowrap=0; n_absent=0; n_real=0

while read -r kind sym rest; do
    case "$kind" in
    SHIM)
        n_shim=$((n_shim+1))
        grep -qx "$sym" "$TMP/shim_def" \
            || bad "$sym は esp/p4shim/*.c が定義しているはずだが、定義していない"
        ;;
    LIVE)
        n_live=$((n_live+1))
        grep -qx "$sym" "$TMP/shim_def" \
            || bad "$sym は esp/p4shim/*.c が定義しているはずだが、定義していない"
        grep -qx "$sym" "$TMP/elf_def" \
            || bad "$sym が最終 ELF に残っていない（誰も呼んでいない＝配線が切れている）"
        ;;
    GCED)
        n_gced=$((n_gced+1))
        grep -qx "$sym" "$TMP/elf_def" \
            && bad "$sym が最終 ELF に残っている（死んだはずの方式(a) 経路が生きている）"
        ;;
    CLIC)
        n_clic=$((n_clic+1))
        grep -qx "$sym" "$TMP/clic_def" \
            || bad "$sym は C-1 シムが定義しているはずだが、定義していない"
        grep -qx "$sym" "$TMP/shim_def" \
            && bad "$sym を esp/p4shim が**も**定義している（多重定義／横取り）"
        ;;
    WRAP)
        n_wrap=$((n_wrap+1))
        grep -qx "$sym" "$TMP/cmake_wrap" \
            || bad "--wrap=$sym が CMake 側に無い（表と CMake が食い違っている）"
        ;;
    NOWRAP)
        n_nowrap=$((n_nowrap+1))
        grep -qx "$sym" "$TMP/cmake_wrap" \
            && bad "$sym を --wrap してはいけない（C-1 シムが実利用者を失う）"
        grep -qx "__wrap_$sym" "$TMP/elf_def" \
            && bad "__wrap_$sym が最終 ELF に居る（wrap が効いてしまっている）"
        ;;
    ABSENT)
        n_absent=$((n_absent+1))
        grep -qx "$sym" "$TMP/elf_def" \
            && bad "$sym が最終 ELF に居る（IDF システム層の混入）"
        ;;
    REAL)
        n_real=$((n_real+1))
        "$NM" --defined-only "$ELF" | grep -qE " [TtWw] $sym\$" \
            || bad "$sym が実体（T）として最終 ELF に無い"
        ;;
    *)
        die2 "表の種別が不明: '$kind'（$CONF）"
        ;;
    esac
done < "$TMP/conf"

#  ---- 表に載っていない構造的な検査 ----
#  (c) cfg pass3 用の weak スタブが混ざっていない
if find "$OBJDIR" -name 'idf_link_stubs.c.obj' | grep -q .; then
    bad "idf_link_stubs.c がリンク対象に居る（seam では不要・weak が strong を遮蔽し得る）"
fi
#  (e) __real_* の未解決が残っていない
if grep -q '^__real_' "$TMP/elf_undef"; then
    bad "__real_* の未解決が残っている: $(grep '^__real_' "$TMP/elf_undef" | tr '\n' ' ')"
fi
#  未解決が 1 つでもあれば seam は起動しない
n_undef=$(wc -l < "$TMP/elf_undef")
[ "$n_undef" -eq 0 ] || bad "未解決シンボルが $n_undef 件ある"

#  --wrap の本数が表と CMake で一致していること（片方に余分が無いか）
n_wrap_conf=$(awk '$1=="WRAP"{n++} END{print n+0}' "$TMP/conf")
if [ "$n_wrap_conf" -ne "$n_cw" ]; then
    bad "--wrap の本数が食い違う（表=$n_wrap_conf / CMake=$n_cw）"
fi

if [ "$ng" -ne 0 ]; then
    echo "[p4-seam-eth-audit] NG $ng 件" >&2
    exit 1
fi
say "OK: SHIM $n_shim / LIVE $n_live / GCED $n_gced / CLIC $n_clic / WRAP $n_wrap / NOWRAP $n_nowrap / ABSENT $n_absent / REAL $n_real（比較 $((n_shim+n_live*2+n_gced+n_clic*2+n_wrap+n_nowrap*2+n_absent+n_real)) 件・未解決 0）"
exit 0
