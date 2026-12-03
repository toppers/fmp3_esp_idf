#!/bin/bash
#
#  esp/build_bt_incflags.txt・esp/build_ble_incflags.txt には、過去のセッションで
#  生成された際の絶対パス（$HOME/TOPPERS/esp32_s3、$HOME/TOPPERS/asp3_esp_idf）が
#  ハードコードされている。本リポジトリを別の場所（例：$HOME/TOPPERS/ESP32/esp32_s3）
#  にクローンした環境では、これらのincludeパスが解決できずBT/BLEビルドが
#  「sdkconfig.h: No such file or directory」「soc/soc.h: No such file or directory」
#  等で失敗する（docs/environment-setup.mdが前提とする正準パスと実際のクローン先が
#  食い違うため）。同様にconfigure.rb/各build_*.shが既定で参照するFMP3本体
#  （$HOME/TOPPERS/fmp3_trunk）も、SVNチェックアウト先が別名（例：
#  $HOME/TOPPERS/FMP3/work/fmp3_trunk）だと見つからない。
#
#  本スクリプトは、正準パス（$HOME/TOPPERS/esp32_s3、$HOME/TOPPERS/asp3_esp_idf、
#  $HOME/TOPPERS/fmp3_trunk）を実際の場所へのsymlinkとして用意する。冪等
#  （既に正しければ何もしない）。リポジトリ本体・HAL・FMP3のSVN実体は変更しない。
#  これにより以降のbuild_*.shはREPO/FMP3/HAL環境変数を明示指定せずとも動く。
#
#  使い方: bash scripts/fix_legacy_repo_paths.sh
#  （REPO/HAL_REPO/FMP3_REPO環境変数で実際の場所を上書き可能。既定は本スクリプトの
#  場所とHAL・FMP3の既定探索）
#
#  2026-07-17追記（F-8対応）：esp/build_incflags.txt・build_bt_incflags.txt・
#  build_ble_incflags.txt は、リテラルな絶対パス文字列（生成当時の$HOME実値、
#  本リポジトリでは実際には~/TOPPERS/...）を含んでおり、$HOMEが異なる
#  （＝ユーザーアカウントが異なる）環境ではこのスクリプトのsymlink方式でも解決
#  できなかった（symlinkは$HOME/TOPPERS/配下に作るため、$HOME自体が~
#  でないと文字列が一致しない）。上記3ファイルは@IDF@/@REPO@トークン化し、
#  esp/boot/配下の消費スクリプト側で`sed "s#@IDF@#$IDF#g;s#@REPO@#$REPO#g"`により
#  実行時のREPO/HAL環境変数で解決するよう変更した（esp/build_incflags_esp32.txt等、
#  既存の@IDF@/@REPO@パターンに合わせた）。これにより上記3ファイル起因の
#  他ユーザー環境での解決不能問題は解消済み。本スクリプト自体はFMP3本体（SVN
#  チェックアウト先の別名対応）等、他の絶対パス前提の解消には引き続き必要。
#
set -eu

THIS_REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
REPO="${REPO:-$THIS_REPO}"

#  HAL（asp3_esp_idf）の実体探索：環境変数優先、無ければ既知の候補を順に試す。
if [ -n "${HAL_REPO:-}" ]; then
    HAL_REPO="$HAL_REPO"
elif [ -d "$HOME/TOPPERS/ASP3CORE/asp3_esp_idf" ]; then
    HAL_REPO="$HOME/TOPPERS/ASP3CORE/asp3_esp_idf"
elif [ -d "$HOME/TOPPERS/asp3_esp_idf" ] && [ ! -L "$HOME/TOPPERS/asp3_esp_idf" ]; then
    HAL_REPO="$HOME/TOPPERS/asp3_esp_idf"
else
    echo "asp3_esp_idf の実体が見つかりません。HAL_REPO=... で指定してください。" >&2
    exit 1
fi

#  FMP3本体の実体探索（レガシー互換のみ。通常は不要）。
#
#  2026-07-19(2): FMP3本体を git submodule 化した。build_*.sh の既定は
#    FMP3="${FMP3:-$REPO/fmp3/fmp3_core}" ＝ **リポジトリ内の submodule** であり、
#    $HOME/TOPPERS/fmp3_core への外部依存は無くなった。
#    したがって以下の別名作成は「FMP3=$HOME/TOPPERS/fmp3_core を明示指定する
#    古い手順書・凍結スクリプトを動かしたい」場合のためだけに残している。
#    見つからなくても正常（スキップする）。
#
#  submodule を取得する正しい手順は:  git submodule update --init --recursive
#    その後 scripts/setup_fmp3_links.sh（Xtensa の arch/target symlink を張る）。
FMP3_FOUND=1
if [ -n "${FMP3_REPO:-}" ]; then
    FMP3_REPO="$FMP3_REPO"
elif [ -d "$HOME/TOPPERS/FMP3/fmp3_core" ]; then
    FMP3_REPO="$HOME/TOPPERS/FMP3/fmp3_core"
elif [ -d "$HOME/TOPPERS/fmp3_core" ] && [ ! -L "$HOME/TOPPERS/fmp3_core" ]; then
    FMP3_REPO="$HOME/TOPPERS/fmp3_core"
else
    echo "旧 fmp3_core 外部ツリーは見つかりません（スキップ／正常）。" >&2
    echo "FMP3 本体は submodule から供給される: git submodule update --init --recursive" >&2
    FMP3_FOUND=0
fi

CANON_REPO="$HOME/TOPPERS/esp32_s3"
CANON_HAL="$HOME/TOPPERS/asp3_esp_idf"
CANON_FMP3="$HOME/TOPPERS/fmp3_core"

alias_path() {
    local target="$1" link="$2"
    if [ "$(cd "$link" 2>/dev/null && pwd -P)" = "$(cd "$target" && pwd -P)" ]; then
        echo "OK（既に正準）: $link -> $target"
        return 0
    fi
    if [ -L "$link" ]; then
        rm -f "$link"
    elif [ -e "$link" ]; then
        #  symlinkでない既存物（別セッションの残留ビルド成果物等）は退避してから置換する。
        local bak="${link}.bak-$(date +%Y%m%d%H%M%S)"
        echo "既存(symlinkでない)を退避: $link -> $bak"
        mv "$link" "$bak"
    fi
    ln -s "$target" "$link"
    echo "linked: $link -> $target"
}

mkdir -p "$HOME/TOPPERS"
alias_path "$REPO" "$CANON_REPO"
alias_path "$HAL_REPO" "$CANON_HAL"
[ "$FMP3_FOUND" -eq 1 ] && alias_path "$FMP3_REPO" "$CANON_FMP3"

echo "完了。REPO/FMP3/HALの明示指定無しでbuild_*.shが動く状態になった"
echo "（esp/boot/build_*incflags*.txt は現在 @IDF@/@REPO@ トークン化済みでこの症状の対象外）。"
