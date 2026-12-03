#!/bin/bash
#
#  A-1（レビュー 2026-07-30）: 「3 通り × 全 7 構成一致」の **未実施 4 構成**を `--preset` で埋める。
#  この「7 構成」は**2026-07-30 時点の構成数**であって、現在の値ではない
#    （2026-08-04 実測で 10 構成。以後この台本は構成数を持たず、`CMakePresets.json` から導出する）。
#
#  何を測るか: `cmake --preset <p> && cmake --build --preset <p>` で建てた
#    `build/<p>/xip/app_xip.bin` の sha256 が、**記録済み golden と一致するか**。
#  何を測らないか: 綴りを変えた 3 通りの比較（本台本は 1 通りしか建てない）。
#    従って本台本が言えるのは「**この PC の配置から `--preset` で建てて
#    記録済み golden に一致するか**」まで。
#
#  2026-07-30 更新（統合レビュー 2 の B-2）: **golden の写しを廃止した。**
#    旧版は `golden_of()` の case 文に sha をハードコードしていたが、
#    **それは stale になり、実際に `seam-s3-m5` を偽 DIFF にした**
#    （`非公開作業記録/20260730-unl-cpu-same-type-matrix.txt` の s3-m5 行。
#     script の写しが `a9b7982f…` のまま、正本 golden は `3716b0d7…` だった）。
#    ⇒ **正本（`CMakePresets.json` の description）から機械抽出する**
#      （`golden_from_presets.py`。候補が 1 個でなければ **fail-closed で止まる**）。
#
#  2026-08-04 更新: **判定名から「結論」を抜いた**（旧: `DIFF(creds依存)`）。
#    区別すべき 2 つ:
#      (a) **構成の性質**（証明済み・事実）＝「この preset は creds をバイナリに焼き込む」。
#          ⇒ 本台本は `creds_embedded=yes|no` として出す。名前の写しではなく
#            **configure 後の `build/<p>/build.ninja` が生成ヘッダ
#            `generated/a1_wifi_credentials.h` を参照しているか**で判定する（構造から取る）。
#      (b) **観測された差の原因**（未証明）＝「この DIFF が creds のせいか」。
#          ⇒ **言わない。**DIFF には `cause=UNPROVEN` を付ける。
#    なぜ (b) を言えないか（十分条件と必要条件の混同を避ける）:
#      `非公開作業記録/20260804-t1-handB-creds/`（T-1 手B, commit 09b9a7e）で示せたのは
#      「**creds を変えれば sha は必ず動く**」＝**十分条件**まで。
#      「**観測された DIFF が creds のせいである**」＝必要条件は**示せていない**
#      （記録側は sha256 しか残っておらず、旧バイナリ/map/ELF が無いので差分が測れない。
#        さらに creds の mtime は 08-01 11:33 で、問題の窓 08-02 13:11→08-03 09:33 の外にある）。
#    ⇒ **「creds が違うから DIFF で正常」とは書かない。**書けば決着済みと読まれる（偽の権威）。
#      本台本は DIFF を MATCH に読み替えもしない（読み替えると always-pass になる）。
#
#  2026-08-06（フェーズ0 0-8）: `非公開作業記録/20260730-golden-path-independence/`から
#  `scripts/`へ昇格した（GATEの再現性が過去のsteeringディレクトリを掘り当てられるかに
#  依存する状態を解消。詳細`非公開作業記録/20260806-phase0-8-matrix-scripts-promotion/RESULT.md`）。
#  コード内容は無改変（リポジトリルート解決の相対パスのみ`../..`→`..`へ調整）。
#
#  使い方:
#      bash scripts/preset-matrix-run.sh                                              # 既定 4 構成
#      PRESETS="seam-s3-smp" bash scripts/preset-matrix-run.sh                        # 任意指定
#      PRESETS=ALL …                                                                  # ビルド対象すべて
#                                                                                     #   （CMakePresets.json から機械導出）
#      KEEP=1 …                                                                       # build dir を消さない
#      NC=1 …                                                                         # negative control（下記）
#
#  NC=1: `CMakePresets.json` の写しを作って **description の sha を 1 文字変え**、
#    その改変版から抽出した golden で照合する。**FAIL しなければ抽出が効いていない。**
#    （ビルドはしない。既に建ててある `build/<p>/xip/app_xip.bin` を使う。）
#
#  build dir は既定で `rm -rf` してから建てる（stale 経路を作らない＝RESULT.md §7 の規律）。
#
set -u

REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
cd "$REPO" || exit 1
HERE="$(cd "$(dirname "$0")" && pwd -P)"
EXTRACT="$HERE/golden_from_presets.py"

PRESETS="${PRESETS:-seam-s3-m5 seam-s3-m5-wifi seam-s3-wifi seam-lx6-wifi}"
OUT="${OUT:-$REPO/build/matrix-post-preset-rest.txt}"
KEEP="${KEEP:-0}"
NC="${NC:-0}"

[ -x "$(command -v python3)" ] || { echo "python3 が無い（抽出できない）"; exit 1; }
[ -f "$EXTRACT" ] || { echo "抽出器が無い: $EXTRACT"; exit 1; }

#  2026-08-04: `PRESETS=ALL` は **`CMakePresets.json` から機械導出する**。
#   旧版は 7 構成をここにハードコードしていて、**腐っていた**
#     （`seam-lx6-m5-wifi` / `seam-s3-m5-factory` / `seam-lx6-m5-factory` の 3 本が落ちていた
#      ＝ B-2 で golden の写しを廃したのに、**preset 名の写しが同じ欠陥のまま残っていた**）。
#   導出は `golden_from_presets.py --names`。判定は**構造のみ**（hidden / binaryDir /
#     buildPresets との対応）で、`seam-base` を名前で除外してはいない。
#   ここで落ちたら 1 構成も建てない（fail-closed。写しへフォールバックしない）。
if [ "$PRESETS" = "ALL" ]; then
    if ! PRESETS="$(python3 "$EXTRACT" --names 2>&1 | tr '\n' ' ')" || [ -z "${PRESETS// /}" ]; then
        echo "preset 名の機械導出に失敗した。1 構成も建てない。"; echo "$PRESETS"; exit 1
    fi
    echo "[A-1] ALL = $PRESETS"
fi

#  2026-08-03（T-1・統合レビュー E-1/E-9）: matrix 出力に creds sha8 と machine-id sha8 を
#  刻む。値はハードコードせず毎回動的に計算する（PC・creds が変われば刻印も変わる）。
#  これが在れば「wifi 4 構成の DIFF は creds 差か PC 差か」を出力だけで切り分けられる。
#
#  2026-08-07（golden方針(b)）: 本台本は `cmake --preset <p>` を無改変で呼ぶ
#    （`-DA1_LIVE_CREDS=ON` を一切渡さない）ので、**建てるのは常に golden dummy**
#    （`esp/boot/wifi_credentials.golden.sh`、コミット済み・全 PC で同一）。
#    ⇒ 報告する `creds_sha8` は**そのダミーファイルの sha8**にする
#    （これはどの PC でも同じ値になる＝真に再現可能な指紋）。
#    実 creds（`esp/boot/wifi_credentials.sh`）の sha8 は参考情報として
#    別フィールド `live_creds_sha8` で出す（未使用でも計算できるよう残す）。
CREDS_SHA8="$(sha256sum "$REPO/esp/boot/wifi_credentials.golden.sh" 2>/dev/null | cut -c1-8)"
CREDS_SHA8="${CREDS_SHA8:-nogoldenfile}"
LIVE_CREDS_SHA8="$(sha256sum "$REPO/esp/boot/wifi_credentials.sh" 2>/dev/null | cut -c1-8)"
LIVE_CREDS_SHA8="${LIVE_CREDS_SHA8:-nofile}"
MID_SHA8="$(printf '%s' "$(cat /etc/machine-id 2>/dev/null)" | sha256sum | cut -c1-8)"

#  golden は正本から機械抽出する。ここで落ちたら照合しない（fail-closed）。
if ! GOLDEN_TABLE="$(python3 "$EXTRACT" 2>&1)"; then
    echo "golden の抽出に失敗した。照合しない。"; echo "$GOLDEN_TABLE"; exit 1
fi
golden_of() { echo "$GOLDEN_TABLE" | awk -v n="$1" '$1==n {print $2}'; }

#  creds をバイナリに焼き込む構成か（**構成の性質**＝観測できる事実。原因の断定ではない）。
#   名前の写しを持たない: configure 済みの `build/<p>/build.ninja` が、CMake が生成する
#     `generated/a1_wifi_credentials.h`（SSID/PASS が入る。`-include` される）を参照して
#     いるかで決める（CMakeLists.txt の wifi ブロック）。
#   旧版は `seam-s3-wifi|seam-lx6-wifi|seam-s3-m5-wifi` の 3 本を直書きしており、
#     **これも腐っていた**（実測では factory 2 本と `seam-lx6-m5-wifi` も焼き込む＝計 6 本）。
#   戻り値: yes / no / unknown（configure 前など、build.ninja が無くて測れない）。
creds_embedded() {
    local nj="$REPO/build/$1/build.ninja"
    if [ ! -f "$nj" ]; then echo "unknown"; return; fi
    if grep -q "generated/a1_wifi_credentials\.h" "$nj"; then echo "yes"; else echo "no"; fi
}

say() { echo "[A-1] $*"; }

# ---------------------------------------------------------------- NC
if [ "$NC" = "1" ]; then
    say "==== NC: description の sha を 1 文字変えて、照合が FAIL することを見る ===="
    tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
    fails=0; checked=0
    #  2026-07-31（統合レビュー A-3）: **NC の結果も matrix 粒度でファイルに残す。**
    #   従来は散文の標準出力しか残らず、「台本は在るが証跡が無い」状態だった。
    #   B-8 の「再実演できない証跡は証跡ではない」を NC 側にも適用する。
    : > "$OUT"
    for p in $PRESETS; do
        bin="$REPO/build/$p/xip/app_xip.bin"
        if [ ! -f "$bin" ]; then
            say "  $p: 成果物が無いので NC を撃てない（先に建てること）"
            printf 'nc %s - SKIP_NO_BINARY creds_sha8=%s machine_sha8=%s\n' "${p#seam-}" "$CREDS_SHA8" "$MID_SHA8" >> "$OUT"
            continue
        fi
        real="$(golden_of "$p")"
        [ -n "$real" ] || { say "  $p: golden が抽出できない"; exit 1; }
        #  NO_ABSOLUTE_GOLDEN 構成は sha ではなくマーカー文字列なので、
        #    「hex を 1 文字回す」という NC が意味を持たない。
        #    代わりに「そのpresetのdescription行のマーカーだけを重複させる」NC を撃つ
        #    （fail-closed が「記録が無い」と「記録が壊れている」を区別できるかを見る）。
        if [ "$real" = "NO_ABSOLUTE_GOLDEN" ]; then
            marker='GOLDEN_STATUS=NO_ABSOLUTE_GOLDEN'
            awk -v pat="\"name\": \"$p\"" -v mk="$marker" '
                BEGIN { dup = mk mk; hit = 0 }
                index($0, pat) { hit = 1 }
                hit && !done && index($0, mk) {
                    sub(mk, dup); done = 1
                }
                { print }
            ' "$REPO/CMakePresets.json" > "$tmp/CMakePresets.json"
            if ! got="$(PRESETS_FILE="$tmp/CMakePresets.json" python3 "$EXTRACT" "$p" 2>&1)"; then
                say "  $p: NC 発火（NO_ABSOLUTE_GOLDEN マーカー重複＝記録が壊れている、を抽出器が検出した）"
                printf 'nc %s - FIRED_MARKER_DUP creds_sha8=%s machine_sha8=%s\n' "${p#seam-}" "$CREDS_SHA8" "$MID_SHA8" >> "$OUT"
                fails=$((fails+1)); checked=$((checked+1)); continue
            else
                say "  $p: NC が発火しなかった（マーカー重複を検出できていない疑い）got=$got"
                printf 'nc %s - NOT_FIRED_MARKER_DUP(got=%s) creds_sha8=%s machine_sha8=%s\n' "${p#seam-}" "$got" "$CREDS_SHA8" "$MID_SHA8" >> "$OUT"
                checked=$((checked+1)); continue
            fi
        fi
        #  1 文字だけ変える（先頭の hex を回す）
        c="${real:0:1}"; case "$c" in 0) n=1 ;; *) n=0 ;; esac
        bad="$n${real:1}"
        sed "s/$real/$bad/" "$REPO/CMakePresets.json" > "$tmp/CMakePresets.json"
        if ! got="$(PRESETS_FILE="$tmp/CMakePresets.json" python3 "$EXTRACT" "$p" 2>&1)"; then
            say "  $p: 改変版の抽出が失敗した（それも FAIL 扱いでよい）: $got"
            printf 'nc %s - FIRED_EXTRACT_FAILED creds_sha8=%s machine_sha8=%s\n' "${p#seam-}" "$CREDS_SHA8" "$MID_SHA8" >> "$OUT"
            fails=$((fails+1)); checked=$((checked+1)); continue
        fi
        s="$(sha256sum "$bin" | cut -d' ' -f1)"
        checked=$((checked+1))
        if [ "$got" = "$bad" ] && [ "$s" != "$got" ]; then
            say "  $p: NC 発火（改変 golden ${bad:0:8}… と実測 ${s:0:8}… が不一致＝抽出が効いている）"
            printf 'nc %s %s FIRED (改変 golden %s) creds_sha8=%s machine_sha8=%s\n' "${p#seam-}" "$s" "$bad" "$CREDS_SHA8" "$MID_SHA8" >> "$OUT"
            fails=$((fails+1))
        else
            say "  $p: NC が発火しなかった（抽出が正本を読んでいない疑い）got=${got:0:8}… bin=${s:0:8}…"
            printf 'nc %s %s NOT_FIRED (抽出 %s) creds_sha8=%s machine_sha8=%s\n' "${p#seam-}" "$s" "$got" "$CREDS_SHA8" "$MID_SHA8" >> "$OUT"
        fi
    done
    say "NC: $fails / $checked 構成で発火"
    printf 'nc SUMMARY fired=%s checked=%s\n' "$fails" "$checked" >> "$OUT"
    say "出力: $OUT"
    [ "$checked" -gt 0 ] && [ "$fails" = "$checked" ] && { say "NC 成立"; exit 0; }
    say "NC 不成立"; exit 1
fi

# ---------------------------------------------------------------- 本走
: > "$OUT"
for p in $PRESETS; do
    say "==== $p ===="
    g="$(golden_of "$p")"
    if [ -z "$g" ]; then
        say "golden が抽出できない preset: $p（照合しないので止める）"; exit 1
    fi
    [ "$KEEP" = "1" ] || rm -rf "$REPO/build/$p"
    log="$REPO/build/matrix-post-preset-$p.log"
    if ! cmake --preset "$p" > "$log" 2>&1; then
        say "configure 失敗（$log の末尾を見ること）"
        echo "preset ${p#seam-} CONFIGURE_FAILED" >> "$OUT"; tail -5 "$log" | sed 's/^/    /'
        #  2026-09-15（C6 段5 Task 1）: C6 の wifi 構成は依存ライブラリ
        #    （esp/lib/{wpa,lwip}_esp32c6_espidf）が無いと configure が FATAL_ERROR で
        #    止まる（cmake/a1_c6_stage1.cmake が台本名を出す）。上の tail -5 には
        #    Call Stack と「Configuring incomplete」しか写らず、理由（どの台本を先に
        #    回すか）が標準出力に出ない。C6 の preset に限って CMake Error の本文
        #    （先頭の Error 行から Call Stack の直前まで）も写す。判定
        #    （CONFIGURE_FAILED）は変えない。他チップの出力は 1 行も変えない。
        #  2026-09-16（C5 段5 Task 1）: C5 も同じ（esp/lib/{wpa,lwip}_esp32c5_espidf、
        #    cmake/a1_c5_stage1.cmake が台本名を出す）。C6 と同型の case を足す。
        case "$p" in
            seam-c6-*) awk '/^CMake Error/{f=1} /^Call Stack/{f=0} f' "$log" | sed 's/^/    [c6-reason] /' ;;
            seam-c5-*) awk '/^CMake Error/{f=1} /^Call Stack/{f=0} f' "$log" | sed 's/^/    [c5-reason] /' ;;
        esac
        continue
    fi
    if ! cmake --build --preset "$p" >> "$log" 2>&1; then
        say "build 失敗（$log の末尾を見ること）"
        echo "preset ${p#seam-} BUILD_FAILED" >> "$OUT"; tail -15 "$log" | sed 's/^/    /'; continue
    fi
    bin="$REPO/build/$p/xip/app_xip.bin"
    if [ ! -f "$bin" ]; then
        echo "preset ${p#seam-} NO_ARTIFACT" >> "$OUT"; say "成果物が無い: $bin"; continue
    fi
    s="$(sha256sum "$bin" | cut -d' ' -f1)"
    #  verdict は**観測事実だけ**（MATCH / DIFF）。原因は名乗らせない。
    #   DIFF には `cause=UNPROVEN` を付ける＝「この差の原因は未解決である」。
    #     creds を焼く構成であっても、**それが原因だとは言っていない**（冒頭コメント参照）。
    #  2026-08-07: `g` が `NO_ABSOLUTE_GOLDEN` のときは MATCH/DIFF のどちらでもない
    #    第3の verdict にする。この preset には照合すべき絶対基準が無いと**宣言され
    #    ている**（記録が壊れているのではない）ので、**GATE の合否から外す**
    #    （`非公開作業記録/20260807-main-review/dev-agent-prompt-4.md` §2）。
    if [ "$g" = "NO_ABSOLUTE_GOLDEN" ]; then
        v="NO_ABSOLUTE_GOLDEN"
    elif [ "$s" = "$g" ]; then
        v="MATCH"
    else
        v="DIFF cause=UNPROVEN"
    fi
    ce="$(creds_embedded "$p")"
    echo "preset ${p#seam-} $s $v creds_embedded=$ce creds_sha8=$CREDS_SHA8 machine_sha8=$MID_SHA8 live_creds_sha8=$LIVE_CREDS_SHA8" >> "$OUT"
    if [ "$g" = "NO_ABSOLUTE_GOLDEN" ]; then
        say "$p $s $v creds_embedded=$ce  (golden=無し。差分ゲートのみ creds_sha8=$CREDS_SHA8 machine_sha8=$MID_SHA8)"
    else
        say "$p $s $v creds_embedded=$ce  (golden ${g:0:8}… creds_sha8=$CREDS_SHA8 machine_sha8=$MID_SHA8)"
    fi
done

echo
say "==== まとめ（$OUT）===="
cat "$OUT"
