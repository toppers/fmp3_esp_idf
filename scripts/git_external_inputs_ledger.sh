#!/bin/bash
#
#  git の外に在る「ビルド入力」の**内容ハッシュ台帳**を作る／照合する。
#
#  なぜ要るか（2026-08-04・統合レビュー E-8-3）
#    このリポジトリは自己完結しているが、**ビルドに効く入力のうち git に入っていない
#    ものが 6 集合**ある（`非公開作業記録/20260803-lx6-sd-h4/RESULT.md` §11-3）:
#      esp/lib/**（.a と obj/*.o）・esp/ld/*・esp/boot/wifi_credentials.sh・
#      ~/tools/espressif/**・m5/M5GFX・m5/M5Unified（後 2 者は submodule なので
#      git status で足りるが、作業ツリーの改変は内容でしか分からない）。
#    2026-08-03 に libarchive/libjcat が**先頭 16KiB だけ 0 になる**破損を起こしており、
#    SMART は `Power On Hours 17` に対し `Unsafe Shutdowns 19`＝**同じ条件が続いている**。
#    ⇒ 破損は「1 回の事故」ではなく**継続中のリスク**として扱う。
#
#  設計上の約束
#    - **mtime を根拠にしない。内容から取り直す。**（`git status` の stat キャッシュ・
#      `make`/`ninja` の再ビルド判定・`rsync` 既定は、すべて静かな破損に盲目である。）
#    - `.a` については**外部の台帳を持たずに検証できる**——`build_*_libs_*.sh` が
#      `obj/` に `.o` を残したまま `ar rcs` しているので、各メンバーは `obj/<name>.o` と
#      バイト同一であるはず。台帳自身が壊れる問題を回避できるので、こちらを**先に**撃つ。
#    - **fail-closed**: 対象集合が空なら「一致」ではなく**エラー**にする
#      （「対象ゼロ」を合格にしない）。
#
#  使い方:
#      bash scripts/git_external_inputs_ledger.sh snapshot <出力ファイル>
#          … 内容ハッシュ台帳を作る（追記ではなく新規作成）
#      bash scripts/git_external_inputs_ledger.sh verify <台帳ファイル>
#          … 現状と台帳を突き合わせる（差分があれば rc=1）
#      bash scripts/git_external_inputs_ledger.sh selfcheck
#          … 台帳を持たずに `.a` メンバーを `obj/*.o` と照合する（本命・手A-4）
#
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
MODE="${1:-}"

usage() { sed -n '2,34p' "$0"; exit 2; }
[ -n "$MODE" ] || usage

TOOLCHAIN_ROOT="${TOOLCHAIN_ROOT:-$HOME/tools/espressif}"

#  台帳に載せる対象を列挙する（glob で取る。列挙で書くとそこが窓になる）。
list_targets() {
    #  esp/lib（.a と obj/*.o の両方）
    [ -d "$REPO/esp/lib" ] && find "$REPO/esp/lib" -type f \( -name '*.a' -o -name '*.o' \) -print
    #  esp/ld（symlink 先の実体を見る）
    [ -d "$REPO/esp/ld" ] && find -L "$REPO/esp/ld" -type f -print
    #  creds（中身は出さない。ハッシュだけ）
    [ -f "$REPO/esp/boot/wifi_credentials.sh" ] && echo "$REPO/esp/boot/wifi_credentials.sh"
    #  ツールチェーン
    [ -d "$TOOLCHAIN_ROOT" ] && find -L "$TOOLCHAIN_ROOT" -type f -print
}

snapshot() {
    #  変数名は関数ごとに分ける。`tmp` を共有すると verify() の作業ディレクトリを
    #    ここが上書きし、**照合が「差分あり」を名乗って always-fail になる**（実際に踏んだ）。
    local out snap_tmp n
    out="${2:-}"; [ -n "$out" ] || usage
    snap_tmp="$(mktemp)"
    list_targets | sort > "$snap_tmp"
    n="$(wc -l < "$snap_tmp")"
    if [ "$n" -eq 0 ]; then
        rm -f "$snap_tmp"
        echo "対象が 0 件。台帳を作らない（「対象ゼロ」を合格にしない）。" >&2; exit 1
    fi
    {
        echo "# git 外ビルド入力の内容ハッシュ台帳"
        echo "# 生成: $(date -Is)  HEAD=$(cd "$REPO" && git rev-parse --short HEAD)"
        echo "# machine-id sha8=$(printf '%s' "$(cat /etc/machine-id 2>/dev/null)" | sha256sum | cut -c1-8)"
        echo "# TOOLCHAIN_ROOT=$TOOLCHAIN_ROOT"
        echo "# 対象 $n 件。パスは \$REPO / \$HOME を伏せた相対で記録する。"
        echo "# creds は sha256 のみ（中身は絶対に出さない）。"
    } > "$out"
    #  sha256sum の出力からプレフィクスを畳む（PC 間で比較できるように）
    xargs -a "$snap_tmp" -d '\n' sha256sum \
        | sed "s#$REPO/#\$REPO/#; s#$HOME/#\$HOME/#" \
        | sort -k2 >> "$out"
    rm -f "$snap_tmp"
    echo "台帳を作った: $out（$n 件）" >&2
}

verify() {
    local led vdir rc
    led="${2:-}"; [ -n "$led" ] && [ -f "$led" ] || usage
    vdir="$(mktemp -d)"; trap 'rm -rf "$vdir"' RETURN
    #  台帳は .gz でも読めるようにする（8MB を超えるので gzip して保管する運用）。
    case "$led" in *.gz) zcat "$led" ;; *) cat "$led" ;; esac | grep -v '^#' | sort > "$vdir/a"
    snapshot snapshot "$vdir/now.txt"
    grep -v '^#' "$vdir/now.txt" | sort > "$vdir/b"
    #  母数 0 を「一致」と読ませない。
    if [ ! -s "$vdir/a" ] || [ ! -s "$vdir/b" ]; then
        echo "VERDICT ledger=INCONCLUSIVE_EMPTY（台帳 $(wc -l < "$vdir/a") 行 / 現状 $(wc -l < "$vdir/b") 行）"
        return 1
    fi
    if diff -u "$vdir/a" "$vdir/b" > "$vdir/d"; then
        echo "VERDICT ledger=SAME （$(wc -l < "$vdir/a") 件が内容一致）"
        return 0
    fi
    echo "VERDICT ledger=DIFFERS"
    echo "差分（- が台帳側 / + が現状。先頭 40 行）:"
    grep -E '^[-+][^-+]' "$vdir/d" | head -40
    return 1
}

#  台帳を使わない自己検証。`.a` の各メンバーが `obj/<name>.o` と一致するか。
selfcheck() {
    nar=0; nmem=0; nbad=0; nskip=0
    while IFS= read -r a; do
        d="$(dirname "$a")"
        [ -d "$d/obj" ] || { nskip=$((nskip+1)); continue; }
        nar=$((nar+1))
        while IFS= read -r m; do
            [ -n "$m" ] || continue
            nmem=$((nmem+1))
            if [ ! -f "$d/obj/$m" ]; then
                echo "NO_OBJ $(basename "$a")($m)"; nbad=$((nbad+1)); continue
            fi
            if ! ar p "$a" "$m" 2>/dev/null | cmp -s - "$d/obj/$m"; then
                echo "DAMAGED $(basename "$a")($m)"; nbad=$((nbad+1))
            fi
        done < <(ar t "$a" 2>/dev/null)
    done < <(find "$REPO/esp/lib" -type f -name '*.a' 2>/dev/null | sort)

    if [ "$nar" -eq 0 ]; then
        echo "obj/ を伴う .a が 1 つも無い。照合できない（「対象ゼロ」を合格にしない）。" >&2
        echo "VERDICT ar_selfcheck=INCONCLUSIVE_NO_TARGET"; exit 1
    fi
    echo "書庫 $nar 個 / メンバー $nmem 件 / 不一致 $nbad 件（obj/ 無しで飛ばした書庫 $nskip 個）"
    if [ "$nbad" -eq 0 ]; then echo "VERDICT ar_selfcheck=ALL_MEMBERS_MATCH_OBJ"; return 0; fi
    echo "VERDICT ar_selfcheck=MEMBER_MISMATCH"; return 1
}

case "$MODE" in
snapshot)  snapshot "$@" ;;
verify)    verify "$@" ;;
selfcheck) selfcheck ;;
*)         usage ;;
esac
