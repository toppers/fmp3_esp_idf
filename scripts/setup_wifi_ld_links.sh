#!/bin/bash
#
#  ESP32-S3/LX6 向け FMP3 移植: ROM リンカスクリプト(esp/ld)を esp-idf submodule から
#  symlink で供給する。
#
#  ---------------------------------------------------------------------------
#  なぜ必要か（fresh clone からビルドできない問題）
#
#  `esp/.gitignore` は `ld/` と `lib/` を除外している。したがって fresh clone 直後は
#  esp/ld が実質空であり、正準ビルドは次で落ちる:
#
#      ld: cannot open linker script file esp32s3.rom.ld: No such file or directory
#
#  ただし `lib/` の方は populate 不要である（2026-07-20 実測）。正準ビルドが参照する
#    esp/lib/* は**すべてビルド生成物**であり、供給物ではない:
#      - wpa_esp32*_espidf / lwip_esp32*_espidf / bt_esp32s3_espidf
#        … build_{wpa_libs,mbedtls_tls,lwip_lib}_espidf_*.sh が $ESPIDF ソースから生成
#      - Wi-Fi blob(net80211/pp/core/mesh)・coex・PHY・BT controller blob
#        … 正準スクリプトが $ESPIDF/components/*/lib/<chip> を直接 -L 参照する（コピー無し）
#    つまり残っていた自己完結性のギャップは **ROM ld ただ1点**である。
#
#  ---------------------------------------------------------------------------
#  なぜ symlink か（コピーではなく）
#
#  1. **単一供給元を構造的に保証する。** CLAUDE.md の「供給元は esp-idf submodule のみ
#     (ESP-IDF only)」という方針に対し、コピーは submodule の版を上げた瞬間に黙って
#     stale になる（差分が出ないので気づけない）。symlink なら乖離が原理的に起きない。
#  2. **由来が `ls -l` で見える。** どのファイルがどの版から来たかが常に自明。
#  3. 容量ゼロ（コピーだと 272KB。これは主たる理由ではない）。
#
#  相対 symlink を張るので、リポジトリごと移動・コピーしても壊れない
#  （引き継ぎ資料 §6-G の「symlink 越しに古いツリーを黙って読む」事故への配慮）。
#
#  ---------------------------------------------------------------------------
#  版差について（2026-07-20 実測・重要）
#
#  従来 esp/ld に置かれていた ld は esp-idf 由来ではなく $HAL ツリー
#  (asp3_esp_idf/hal/components/esp_rom/...) 由来で、30 本中 **8 本が esp-idf 版と
#  バイト不一致**である（`rom_gpio_matrix_in` 対 `gpio_matrix_in` のような ROM
#  シンボル名の差、`#ifndef __NuttX__` ガードの有無）。
#
#  しかし本プロジェクトのコードは `esp_rom_*` API 名のみを参照しており、差のある生
#  ROM シンボルを直接使っていない。実測で **S3 Wi-Fi / LX6 Wi-Fi / S3 BLE の 3 本とも
#  app_xip.bin がバイト同一**であることを確認済み（SOURCE_DATE_EPOCH 固定・対照実験）。
#  したがって esp-idf 供給への切替は非退行である。
#
#  例外: `esp32.rom.newlib-nano.blexip.ld` は esp-idf に存在しない本リポジトリ固有版で
#  あり、**git 管理下にある**。本スクリプトは追跡ファイルを決して上書きしない。
#
#  ---------------------------------------------------------------------------
#  使い方:
#      git clone <repo> && cd <repo>
#      git submodule update --init --recursive     # --recursive 必須
#      bash scripts/setup_wifi_ld_links.sh
#      bash scripts/setup_fmp3_links.sh
#      REPO=$PWD bash esp/boot/build_seam_s3_wifi_espidf3_esp32s3.sh
#
set -eu

#  pwd -P（物理パス）。symlink 経由で呼ばれても同じ実体を指すようにする。
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
LD_DIR="$REPO/esp/ld"

#  ---------------------------------------------------------------------------
#  secret-guard（pre-commit フック）を有効にする  ——  2026-08-05 追加
#
#  `core.hooksPath` は**ローカル git 設定であり追跡されない**。したがって
#  fresh clone した機械では、明示的に設定するまで
#  `.githooks/pre-commit`（→ `scripts/check_no_secrets.sh`）は**一度も走らない**。
#  CI も無い（`.github/workflows` が無い）ので、そのとき**ガードはゼロ**である。
#
#  README／CLAUDE.md の「1 行」に頼らない。**fresh clone で必ず走るこの台本に同梱する。**
#    （実際、2026-08-05 のレビュー時点でこの clone は未設定だった＝実演として無防備だった。）
#
#  別の値が既に設定されている場合は**黙って上書きしない**（他の用途を壊しうる）。
#    その代わり、ガードが効いていないことを**警告として大書**する。
#  ---------------------------------------------------------------------------
setup_git_hooks() {
    local want=".githooks" cur
    if ! git -C "$REPO" rev-parse --git-dir >/dev/null 2>&1; then
        echo "警告: git リポジトリではないので core.hooksPath を設定できない。" >&2
        echo "   ⇒ secret-guard（Wi-Fi 資格情報の commit 阻止）は**効かない**。" >&2
        return 0
    fi
    cur=$(git -C "$REPO" config --get core.hooksPath || true)
    if [ "$cur" = "$want" ]; then
        echo "secret-guard: core.hooksPath=$want（設定済み・変更なし）"
    elif [ -z "$cur" ]; then
        git -C "$REPO" config core.hooksPath "$want"
        echo "secret-guard: core.hooksPath を $want に設定した（未設定だった）"
    else
        echo "警告: core.hooksPath が別の値（$cur）に設定されている。上書きしない。" >&2
        echo "   ⇒ .githooks/pre-commit が走らないなら secret-guard は**効かない**。" >&2
        echo "   意図的でないなら: git -C \"$REPO\" config core.hooksPath $want" >&2
        return 0
    fi
    #  設定しただけでは「効く」と言えない。フック本体と検査器の存在まで見る。
    if [ ! -x "$REPO/$want/pre-commit" ] && [ ! -f "$REPO/$want/pre-commit" ]; then
        echo "警告: $want/pre-commit が無い ⇒ secret-guard は効かない。" >&2
    elif [ ! -f "$REPO/scripts/check_no_secrets.sh" ]; then
        echo "警告: scripts/check_no_secrets.sh が無い ⇒ secret-guard は効かない。" >&2
    fi
}
setup_git_hooks

if [ ! -d "$ESPIDF/components/esp_rom" ]; then
    echo "esp-idf submodule が未取得です: $ESPIDF" >&2
    echo "  git submodule update --init --recursive" >&2
    exit 1
fi

#  ---------------------------------------------------------------------------
#  preflight: esp-idf の**入れ子 submodule**が取れているか
#
#  これが fresh clone 最大の罠である。`--init` だけだと esp_wifi/lib（Wi-Fi blob 本体）
#    や lwip/mbedtls/nimble（ソース供給）が空のままで、ビルドは ld ではなく
#    `fatal error: lwip/ip4_addr.h: No such file or directory` のような
#    **一見無関係なコンパイルエラー**で落ちる。原因を ld と誤認しやすいので明示検査する。
#  ---------------------------------------------------------------------------
missing=0
check_nested() {
    #  $1: esp-idf からの相対パス, $2: 説明
    if [ ! -d "$ESPIDF/$1" ] || [ -z "$(ls -A "$ESPIDF/$1" 2>/dev/null)" ]; then
        echo "  未取得: $1  ($2)" >&2
        missing=$((missing + 1))
    fi
}
check_nested components/esp_wifi/lib          "Wi-Fi blob (net80211/pp/core/mesh)"
check_nested components/esp_phy/lib           "PHY blob (phy/rtc)"
check_nested components/esp_coex/lib          "coexist blob"
check_nested components/lwip/lwip             "lwip ソース"
check_nested components/mbedtls/mbedtls       "mbedtls ソース"
check_nested components/bt/host/nimble/nimble "NimBLE ホスト (BLE ビルド用)"
check_nested components/bt/controller/lib_esp32c3_family "BT controller blob (S3 BLE用)"
check_nested components/bt/controller/lib_esp32          "BT controller blob (LX6用)"
if [ "$missing" -gt 0 ]; then
    echo "esp-idf の入れ子 submodule が $missing 件未取得です。次を実行してください:" >&2
    echo "  git submodule update --init --recursive" >&2
    exit 1
fi

mkdir -p "$LD_DIR"

#  追跡ファイル（= リポジトリ固有版）は絶対に触らない。
is_tracked() {
    git -C "$REPO" ls-files --error-unmatch "esp/ld/$1" >/dev/null 2>&1
}

#  $1 = 供給元の絶対パス, $2 = ファイル名
link_ld() {
    local src="$1" name="$2" dst="$LD_DIR/$2" rel
    if is_tracked "$name"; then
        echo "保護(git管理下・リポジトリ固有版): $name"
        kept=$((kept + 1))
        return 0
    fi
    #  esp/ld/ から見た相対パスにする（リポジトリを移動しても壊れないように）
    rel="../../${src#"$REPO"/}"
    if [ -L "$dst" ]; then
        if [ "$(readlink "$dst")" = "$rel" ]; then
            unchanged=$((unchanged + 1))
            return 0
        fi
        rm -f "$dst"
    elif [ -e "$dst" ]; then
        #  実体ファイル（旧 $HAL 供給のコピー）が居る場合。黙って消すと
        #    「消えたことに気づかない」ので明示的に報告してから置き換える。
        echo "置換(旧コピー→symlink): $name"
        rm -f "$dst"
    fi
    ln -s "$rel" "$dst"
    linked=$((linked + 1))
}

linked=0; unchanged=0; kept=0
for chip in esp32 esp32s3; do
    srcdir="$ESPIDF/components/esp_rom/$chip/ld"
    [ -d "$srcdir" ] || { echo "供給元が見つかりません: $srcdir" >&2; exit 1; }
    for f in "$srcdir"/*.ld; do
        link_ld "$f" "$(basename "$f")"
    done
done

echo "esp/ld: 新規/更新 symlink=$linked  変更なし=$unchanged  保護(追跡)=$kept"
echo "  供給元: $ESPIDF/components/esp_rom/{esp32,esp32s3}/ld"

#  ---------------------------------------------------------------------------
#  検証: 正準ビルドが実際に -T で要求する ld が全て解決できるか。
#  （symlink が壊れていないかも同時に見る。-e は symlink を追って判定する）
#  ---------------------------------------------------------------------------
required="esp32s3.rom.ld esp32s3.rom.api.ld esp32s3.rom.libc.ld esp32s3.rom.libgcc.ld \
esp32s3.rom.newlib.ld esp32s3.rom.version.ld esp32s3.rom.bt_funcs.ld \
esp32.rom.ld esp32.rom.api.ld esp32.rom.libc-funcs.ld esp32.rom.libgcc.ld \
esp32.rom.newlib-data.ld esp32.rom.newlib-nano.blexip.ld"
bad=0
for f in $required; do
    [ -e "$LD_DIR/$f" ] || { echo "  解決不能: $f" >&2; bad=$((bad + 1)); }
done
if [ "$bad" -gt 0 ]; then
    echo "正準ビルドに必要な ld が $bad 件不足しています。" >&2
    exit 1
fi
echo "正準ビルド必須 ld $(set -- $required; echo $#) 本すべて解決可能。"
