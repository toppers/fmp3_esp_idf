#!/bin/sh
#  golden ビルドが使うダミー Wi-Fi 認証情報（2026-08-07・golden方針(b)）。
#
#  このファイルは**コミット済み**であり、公開ツリーにも含まれる。
#  値は実 AP には絶対に繋がらない（意図的にそう作ってある）。
#  このファイルは秘密ではないので、`redact_secrets.sh`/`check_no_secrets.sh`
#    の針には**しない**（針は引き続き `esp/boot/wifi_credentials.sh` だけ）。
#
#  なぜ在るか:
#    従来、wifi/ble 系 preset の golden 基準は実 creds
#    （`esp/boot/wifi_credentials.sh`、PC ごと・ローテーションごとに値が
#    変わる gitignore 済みファイル）に依存していた。実 creds は生きた
#    資源（AP を変える・ローテーションする）であり、golden の「不変の
#    基準」と両立しない——実際に 3 度、基準 creds が失われて golden の
#    絶対比較ができなくなった（`非公開作業記録/20260807-main-review/README.md`
#    A-1・`非公開作業記録/20260807-p18-golden-no-absolute/RESULT.md`）。
#  ⇒ **golden の基準はこのダミー値に固定する。** CMakeLists.txt の
#    `a1_creds_header_into_copt()` は既定（`A1_LIVE_CREDS=OFF`）で
#    このファイルを読む。実機で本物の AP に繋ぐ検証をしたいときだけ
#    `-DA1_LIVE_CREDS=ON` を指定して `esp/boot/wifi_credentials.sh`
#    （実 creds、要 `wifi_credentials.sh.example` からのコピー）へ切り替える。
#
#  値は `esp/app/wifi_sta.c` 等が creds ファイル不在時に使っていた
#  従来の既定値（`CHANGE_ME_SSID`/`CHANGE_ME_PASS`）と同じにしてある
#  （意味論を変えない・値を1箇所に集約する）。

WIFI_STA_SSID="CHANGE_ME_SSID"
WIFI_STA_PASS="CHANGE_ME_PASS"
