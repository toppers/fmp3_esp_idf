#
#  資格情報ヘッダの生成（`A1_LIVE_CREDS` と `a1_creds_header_into_copt()`）
#
#  2026-08-16 に `CMakeLists.txt` から**中身を 1 バイトも変えずに**移した。
#  移した理由: P4 分岐（`CMakeLists.txt:88-91` の `return()`）より後ろに
#  あったため P4 から呼べず、しかし**秘密を扱うコードを複製したくない**。
#
#  呼び方は従来どおり——`R`（リポジトリ root）を呼び出し側で定義してから
#  `a1_creds_header_into_copt()` を呼ぶ。結果は `WIFI_COPT` へ
#  `-include <生成ヘッダ>` として積まれる（macro なのでスコープを作らない）。
#

#
#  資格情報ヘッダの生成（2026-08-07 にマクロへ括り出した）
#
#  なぜ macro か: CMake の function は新しいスコープを作るので、
#    中の list(APPEND WIFI_COPT ...) が呼び出し側へ伝わらない。
#    macro はスコープを作らないので従来と同じ意味になる。
#
#  なぜ括り出したか: 合成構成（A1_BLE_WIFI）でも同じものが要るが、
#    **秘密を扱うコードを 2 箇所に複製したくない**
#    （0700→0600→書き込みの順序は初回 configure の窓を塞ぐためのもので、
#     写すと必ず片方が古くなる）。
#
#  A1_LIVE_CREDS（2026-08-07・golden方針(b)・opt-in・既定 OFF）:
#    **既定では実 creds（esp/boot/wifi_credentials.sh）を読まない。**
#    代わりに `esp/boot/wifi_credentials.golden.sh`（コミット済み・値は
#    ダミー）を読む。理由: 実 creds は PC ごと・ローテーションごとに
#    値が変わるため、それを golden の基準にすると**絶対基準が原理的に
#    維持できない**（3 度失われた経緯: `非公開作業記録/20260807-main-review/
#    README.md` A-1・`非公開作業記録/20260807-p18-golden-no-absolute/RESULT.md`）。
#    ⇒ **golden の基準はダミー値に固定し、常にどの PC でも再現できる
#    ようにする。** 実機で本物の AP へ繋ぐ検証をしたいときだけ
#    `-DA1_LIVE_CREDS=ON` を明示する（この場合ビルドは golden ではなくなる）。
#    **帰結**: 既定でビルドした wifi/ble 系 preset は実際の AP へは
#    繋がらない（`WIFI_STA_SSID="CHANGE_ME_SSID"` のダミー値のまま）。
#    実機で疎通確認するときは必ず `A1_LIVE_CREDS=ON` を付けること。
#    `esp/boot/wifi_credentials.golden.sh` の値は**秘密ではない**
#    （コミット済み・公開ツリーにも含まれる）ので `redact_secrets.sh`/
#    `check_no_secrets.sh` の針には**しない**——針は引き続き
#    `esp/boot/wifi_credentials.sh`（実 creds）だけを見る。
option(A1_LIVE_CREDS "read esp/boot/wifi_credentials.sh (real AP creds) instead of the committed golden dummy. OFF(既定)=golden dummy, ON=実AP接続用（golden ではなくなる）" OFF)
macro(a1_creds_header_into_copt)
            if(A1_LIVE_CREDS)
                set(_a1_creds_src "${R}/esp/boot/wifi_credentials.sh")
                if(NOT EXISTS ${_a1_creds_src})
                    message(FATAL_ERROR
                        "A1_LIVE_CREDS=ON だが ${_a1_creds_src} が無い。"
                        "実 AP 接続用のビルドを要求されたのに creds が無いまま"
                        "ダミー値へ黙って落ちることはしない（fail-closed）。"
                        "cp esp/boot/wifi_credentials.sh.example esp/boot/wifi_credentials.sh"
                        " してから値を書くこと。")
                endif()
                set(_a1_creds_origin "live（A1_LIVE_CREDS=ON。実 AP 接続用。golden ではない）")
            else()
                set(_a1_creds_src "${R}/esp/boot/wifi_credentials.golden.sh")
                if(NOT EXISTS ${_a1_creds_src})
                    message(FATAL_ERROR
                        "${_a1_creds_src} が無い（コミット済みのはずのファイルが消えている）。"
                        "golden の基準ダミー値が読めないまま黙ってビルドしない（fail-closed）。")
                endif()
                set(_a1_creds_origin "golden dummy（既定。実 AP へは繋がらない）")
            endif()
                file(STRINGS ${_a1_creds_src} _cred_ssid REGEX "^WIFI_STA_SSID=")
                file(STRINGS ${_a1_creds_src} _cred_pass REGEX "^WIFI_STA_PASS=")
                string(REGEX REPLACE "^WIFI_STA_SSID=\"?([^\"]*)\"?.*$" "\\1" _ssid "${_cred_ssid}")
                string(REGEX REPLACE "^WIFI_STA_PASS=\"?([^\"]*)\"?.*$" "\\1" _pass "${_cred_pass}")
                set(_a1_cred_d "${CMAKE_BINARY_DIR}/generated")
                set(_a1_cred_h "${_a1_cred_d}/a1_wifi_credentials.h")
                #
                #  2026-07-31（統合レビュー 2 の B-7 第 3 項・写しの再構成で脱落していた項）:
                #   **`file(WRITE)` → `file(CHMOD)` の順だと、初回 configure に限り
                #   「値が入っているのに mode が umask のまま」という窓が開く。**
                #   `file(WRITE)` は**新規作成時に既定 umask（多くは 0644/0664）で作る**ので、
                #   CHMOD が走るまでの間、同一 PC の他ユーザが PASS を読める。
                #   2 回目以降はファイルが既に 0600 で在るため窓は開かない
                #   ＝ **初回だけ**という、最も見つけにくい形だった。
                #
                #  【対処】**秘密が入る前に器を閉じる**。順序を
                #   ディレクトリ 0700 → 空ファイル 0600 → 中身を書く、に変えた。
                #   `file(WRITE)` は既存ファイルを**切り詰めるだけで mode を変えない**ので、
                #   **値が入った瞬間には既に 0600 である**。
                #  【残る穴（正直に書く）】初回 configure の一瞬、まだ空のファイル／
                #   ディレクトリを他ユーザが開いて fd を保持し続ければ、後から中身を読める。
                #   **秘密が露出する窓は閉じたが、fd 保持の競合までは閉じていない。**
                #   これを閉じるなら生成先を 0700 の専用ディレクトリごと configure 前に用意する。
                file(MAKE_DIRECTORY "${_a1_cred_d}")
                file(CHMOD "${_a1_cred_d}"
                     PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
                file(TOUCH "${_a1_cred_h}")
                file(CHMOD "${_a1_cred_h}" PERMISSIONS OWNER_READ OWNER_WRITE)
                #  マクロは C 文字列リテラルへ展開させる（"..." を含める）。
                #  `configure_file` ではなく `file(WRITE)`（テンプレートを置くと値が
                #   別ファイルへ写るだけで、隠す先が増える）。
                file(WRITE "${_a1_cred_h}"
    "/*  自動生成（CMake configure 時）。値が入るので **コミットしない**。\n"
    "    build/ は gitignore 済み。mode 0600。#54 の対処。\n"
    "    由来: ${_a1_creds_origin} */\n"
    "#define WIFI_STA_SSID \"${_ssid}\"\n"
    "#define WIFI_STA_PASS \"${_pass}\"\n")
                #  上の TOUCH+CHMOD で既に 0600 なので、この CHMOD は**冗長**である。
                #   それでも残す: TOUCH/CHMOD が効かない CMake / FS でも、ここで必ず絞られる。
                file(CHMOD "${_a1_cred_h}" PERMISSIONS OWNER_READ OWNER_WRITE)
                list(APPEND WIFI_COPT "-include" "${_a1_cred_h}")
endmacro()
