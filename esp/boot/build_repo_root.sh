#  =============================================================================
#  build_repo_root.sh — REPO を「台本自身の位置」から解決し、__FILE__ を畳む
#                       コンパイラフラグ（PREFIX_MAP）を用意する。
#
#  これは **source 専用**である（実行しない）。呼び出し側の 1 行目付近で
#
#      . "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
#
#  と書く。`$0` ではなく `${BASH_SOURCE[0]}` を使うのは、呼び出し側が
#  `. script.sh` の形で source されたときにも自分の位置を正しく取るためである。
#
#  ---------------------------------------------------------------------------
#  【なぜ要るか（2026-08-06）】
#  従来、`esp/boot/build_*_espidf_*.sh` は 17 本すべてが
#      REPO="${REPO:-$HOME/TOPPERS/esp32_s3}"
#  と書いていた。これは 2 つの害があった。
#
#   (1) **リポジトリの置き場所を固定してしまう。** ディレクトリ名を変えると
#       台本が黙って `$HOME/TOPPERS/esp32_s3`（＝存在しない場所、あるいは
#       別のツリー）を見に行く。fail-closed ではない。
#   (2) **その絶対パスが `esp/lib/*.a` に焼かれる。** 台本は ESP-IDF の
#       ソースを `$REPO/esp-idf/components/...` という絶対パスで gcc に渡すので、
#       `assert()` / `LWIP_ASSERT` / `ESP_LOG` 等が展開する `__FILE__` が
#       絶対パスのまま `.rodata` に入る。実測（2026-08-06・変更前）:
#       **`esp/lib` 配下の .a に 94 本**（lwip×26×2, sdspi 14+13, psram 7,
#       i2s 6, bt_hal 1+1）。これが最終バイナリまで届くので、
#       **golden がリポジトリの置き場所に依存する**。
#
#  自前ソース側（CMake ビルド）は 2026-07-30 に `-fmacro-prefix-map` で
#    同じ問題を解決済みである（`CMakeLists.txt` :1455 付近、
#    `非公開作業記録/20260730-golden-path-independence/RESULT.md`）。
#    **その処置がこの台本群に及んでいなかった**、というのが本ファイルの動機。
#
#  【なぜ `-ffile-prefix-map` ではないか】
#   `-ffile-prefix-map` は DWARF のパス（`-fdebug-prefix-map` 相当）まで書き換え、
#   gdb / OpenOCD のソース解決を壊す。本プロジェクトは JTAG デバッグを一次作業に
#   使っている。`app_xip.bin` は objcopy -O binary で DWARF を含まないので、
#   バイト再現性には `__FILE__` の畳み込みだけで足りる。
#   （＝ CMake 側と同じ判断。同じ流儀に揃えてある。）
#
#  【マップの綴り】
#   `$REPO` そのものを使う。台本は全ソースを `$REPO/...` の形で gcc に渡すので、
#   マップの綴りとコマンドラインの綴りは**構造的に一致する**
#   （CMake 側が REALPATH 綴りと SOURCE_DIR 綴りの 2 本を渡さねばならなかったのは、
#    target.cmake が REALPATH で正規化するせいで綴りが 2 通り現れるからで、
#    ここにはその事情が無い）。
#   `REPO` を環境変数で上書きした場合も、上書きした綴りがそのまま両方に効く。
#  =============================================================================

#  自己解決。`pwd -P` で symlink を解決した実体綴りにする（決定的にするため）。
_brr_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" 2>/dev/null && pwd -P)"
if [ -z "${_brr_dir:-}" ]; then
    echo "build_repo_root.sh: 自分の位置を解決できない（fail-closed）" >&2
    exit 1
fi

#  環境変数 REPO による上書きは残す（既存の呼び出し方を壊さない）。
REPO="${REPO:-$(cd "$_brr_dir/../.." 2>/dev/null && pwd -P)}"

#  fail-closed: 妥当性を確かめる。`$HOME/...` へ黙って落ちない。
if [ -z "${REPO:-}" ] || [ ! -f "$REPO/esp/boot/build_check.sh" ] || [ ! -d "$REPO/esp/boot" ]; then
    echo "build_repo_root.sh: REPO の解決に失敗した: REPO='${REPO:-}'" >&2
    echo "   （台本は \$REPO/esp/boot/ に在る前提。REPO 環境変数で明示指定もできる）" >&2
    exit 1
fi
unset _brr_dir

#  __FILE__ をリポジトリ相対に畳む。各台本の CFLAGS に \$PREFIX_MAP を入れること。
PREFIX_MAP="-fmacro-prefix-map=$REPO/="

#  ---------------------------------------------------------------------------
#  SOURCE_DATE_EPOCH（2026-08-06・0-7a／既存計画 G-2）
#  ---------------------------------------------------------------------------
#  `__DATE__` / `__TIME__` を実時計から切り離す。値は **CMake preset と同じ
#  `1500000000`**（`CMakePresets.json` の seam-base の environment）。
#
#  【なぜここか】既存計画 G-2 は「`build_bt_hal_lib_*.sh` が未設定」と書いているが、
#  **実測は `esp/boot/build_*_espidf_esp32*.sh` の 14 本すべてが未設定**である
#  （2026-08-06・`grep -c SOURCE_DATE_EPOCH` が 14 本とも 0）。
#  ⇒ 倣うべき「他の台本の流儀」は存在しない。**列挙せず、14 本が共通で source する
#    ここに 1 箇所だけ置く**（配線側で対象を列挙しない＝統合レビュー §10 規則2。
#    列挙は必ず漏れ、漏れても警告が出ない）。
#
#  【これは潜在バグの封鎖であって、現行バグの修正ではない】実測（2026-08-06）:
#   ・lib 台本がコンパイルする ESP-IDF コンポーネント（bt / lwip / mbedtls /
#     wpa_supplicant / esp_driver_sdspi）と自前ソース（`esp/` `m5/` `fmp3/`）に
#     `__DATE__` / `__TIME__` を含むファイルは **0 件**。
#   ・`esp/lib` の `.a` **14 本すべて**で「`Mon DD YYYY`」形式・「`HH:MM:SS`」形式の
#     文字列は **0 件**。
#   ⇒ **今この穴から漏れているものは無い。**将来 `__DATE__` を使うソースが 1 本
#     混ざった瞬間に golden が毎ビルド動くのを、あらかじめ塞ぐだけである。
#   対照（positive control）: 本フラグが実際に効くことは
#     `非公開作業記録/20260806-golden-retake/logs/sde-pc.txt` で実演した
#     （未設定＝実時計 / `1500000000` / `1000000000` の 3 通りで `.o` が 3 通りに割れ、
#      同値では再現する）。これが無ければ「`.a` が不変」は「そもそも効いていない」と
#      区別できない。
#
#  `REPO` と同じく**環境変数による上書きは残す**（既存の呼び出し方を壊さない）。
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1500000000}"
