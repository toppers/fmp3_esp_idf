#!/bin/bash
#  Ethernet アプリ（方式(a)）の最終リンクまでを組み立てる。
#  ======================================================
#  段E（2026-08-15・Unit PoE-P4）。
#  作法の移植元: P4 repo `eth_p4_module/apps/_build_eth_common.sh`（598 行・読み取りのみ）。
#  **移植ではなく書き直し**である——移植元は configure.rb+make（classic）前提で、
#  本 repo の classic は 2026-07-20 に全廃されている。FMP3 側は CMake
#  （cmake/a1_p4_stage1.cmake の A1_P4_ETH）へ載せ、IDF 側の作法だけを写した。
#
#  【組み立ての全体像】
#    liblwip.a  … esp/boot/build_lwip_lib_espidf_esp32p4.sh（submodule の lwIP src）
#    libeth.a   … esp/eth/build_eth_lib_espidf_esp32p4.sh（IDF の esp_eth・FreeRTOS シム込み）
#    libfmp3.a  … fmp_loader の build_fmp3_lib.sh → CMake（FMP3 本体＋eth グルー）
#    最終リンク … idf.py（fmp_loader）。--wrap 16 記号 ＋ 2 つの .a を --whole-archive
#
#  【上書きコンポーネント 3 本（外すと動かない）】
#    esp/eth/lwip       … IDF lwip をヘッダのみに（FreeRTOS sys_arch を締め出す）
#    esp/eth/esp_netif  … esp_netif_lwip.c を作らせない
#    esp/eth/esp_event  … 同期ディスパッチ版。**外すと esp_eth_start が 263 で落ちる**
#
#  使い方:
#    bash esp/eth/build_eth_app_p4.sh
#  主な環境変数:
#    FMP_APPNAME     アプリ名（既定 fmp_eth_sta）
#    PRC_NUM         プロセッサ数（既定 2）
#    FMP_BOARD       ボード（既定 unit_poe_p4）
#    NET_SERVER_IP   UDP/TCP/HTTP の相手（未設定なら ping のみ）
#    NET_SERVER_UDP_PORT / NET_SERVER_TCP_PORT / NET_HTTP_PORT
#    NET_PING_EXTRA_IP  gw 以外にもう 1 本 ping を撃つ相手（判定には入れない・報告のみ）
#    ETH_APP_BUILD   IDF のビルドディレクトリ（既定 build/p4-eth-app）
#    SKIP_LIBS=1     liblwip.a / libeth.a を作り直さない
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
cd "$REPO" || exit 1

APPNAME="${FMP_APPNAME:-fmp_eth_sta}"
PRC="${PRC_NUM:-2}"
BOARD="${FMP_BOARD:-unit_poe_p4}"
PROJ="$REPO/fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_loader"
IDF_BUILD="${ETH_APP_BUILD:-$REPO/build/p4-eth-app}"
LIBETH="$REPO/esp/lib/eth_esp32p4_espidf/libeth.a"
LIBLWIP="$REPO/esp/lib/lwip_esp32p4_espidf/liblwip.a"

say() { echo "[p4-eth-app] $*"; }
die() { echo "[p4-eth-app] 中止: $*" >&2; exit 1; }

command -v idf.py >/dev/null || die "idf.py が無い。先に:
  export IDF_PATH=$REPO/esp-idf IDF_TOOLS_PATH=\$HOME/tools/espressif; . \$IDF_PATH/export.sh"

# ---------------------------------------------------------------- 1. 依存ライブラリ
if [ "${SKIP_LIBS:-0}" != "1" ]; then
    say "==== 1/4 liblwip.a ===="
    bash "$REPO/esp/boot/build_lwip_lib_espidf_esp32p4.sh" >"$REPO/build/p4-eth-lwip.log" 2>&1 \
        || { tail -20 "$REPO/build/p4-eth-lwip.log" >&2; die "liblwip.a のビルドに失敗"; }
    say "==== 2/4 libeth.a ===="
    bash "$REPO/esp/eth/build_eth_lib_espidf_esp32p4.sh" >"$REPO/build/p4-eth-lib.log" 2>&1 \
        || { tail -20 "$REPO/build/p4-eth-lib.log" >&2; die "libeth.a のビルドに失敗"; }
fi
[ -f "$LIBETH" ]  || die "libeth.a が無い: $LIBETH"
[ -f "$LIBLWIP" ] || die "liblwip.a が無い: $LIBLWIP"
say "liblwip.a $(stat -c%s "$LIBLWIP") B / libeth.a $(stat -c%s "$LIBETH") B"

# ---------------------------------------------------------------- 2. リンクフラグ
#  移植元 _build_eth_common.sh:75-81 と**同一・同順**の 16 記号。
#  cmake/a1_p4_stage1.cmake の A1_P4_ETH_WRAP_SYMS と揃っていること（下で機械照合する）。
WRAP_SYMS="xTaskCreatePinnedToCore vTaskDelay vTaskDelete \
vTaskGenericNotifyGiveFromISR ulTaskGenericNotifyTake \
xQueueCreateMutex xQueueSemaphoreTake xQueueGenericSend vQueueDelete \
esp_intr_alloc esp_intr_enable esp_intr_free \
esp_timer_create esp_timer_start_periodic esp_timer_stop esp_timer_delete"

#  【二重管理の検出】CMake 側の一覧と食い違ったら止める。
#  片方だけ直すと「wrap したつもりが空振り」になり、実行時にだけ壊れる。
CM_LIST="$(sed -n '/set(A1_P4_ETH_WRAP_SYMS/,/)/p' "$REPO/cmake/a1_p4_stage1.cmake" \
            | sed 's/set(A1_P4_ETH_WRAP_SYMS//; s/)//' | tr -s ' \n' '\n' | /usr/bin/grep -E '^[a-zA-Z_]+$' | sort)"
SH_LIST="$(echo $WRAP_SYMS | tr ' ' '\n' | sort)"
[ "$CM_LIST" = "$SH_LIST" ] || die "--wrap の一覧が CMake 側と食い違う。
--- CMake 側 ---
$CM_LIST
--- 本台本 ---
$SH_LIST"
say "--wrap 記号 $(echo "$SH_LIST" | wc -l) 本（CMake 側と一致）"

WRAP_FLAGS=""
for s in $WRAP_SYMS; do WRAP_FLAGS="$WRAP_FLAGS -Wl,--wrap=$s"; done

# ---------------------------------------------------------------- 3. idf.py
#  【順序が重要】FMP_EXTRA_LDFLAGS は reconfigure より**前**に export すること。
#  後だと --wrap が黙って消え、__real_* が未定義になる（移植元 :336-340 の実測）。
export FMP_EXTRA_LDFLAGS="$WRAP_FLAGS -Wl,--whole-archive $LIBETH $LIBLWIP -Wl,--no-whole-archive"
export FMP_EXTRA_COMPONENT_DIRS="$REPO/esp/eth/lwip:$REPO/esp/eth/esp_netif:$REPO/esp/eth/esp_event"
export FMP_APPNAME="$APPNAME"
export FMP_APP=eth
export PRC_NUM="$PRC"
export FMP_BOARD="$BOARD"
#  eth のアプリへ渡すビルド時定数（NET_SERVER_* 等）。
#  build_fmp3_lib.sh が同名の環境変数を見て CMake の -D へ変換する（引用の面倒を
#  シェルで抱え込まない。文字列の -D は CMake 側で付ける）。
for v in NET_SERVER_IP NET_SERVER_UDP_PORT NET_SERVER_TCP_PORT NET_HTTP_PORT NET_HTTP_PATH NET_PING_EXTRA_IP; do
    val="$(eval echo "\${$v:-}")"
    [ -n "$val" ] && { export "$v"="$val"; say "アプリへの定数: $v=$val"; }
done

#  esp_eth は **最終リンクから外す**（実体は libeth.a が --whole-archive で供給する）。
#  残りは lwIP の compat/posix を要求して壊れるもの（移植元 :312-321 と同じ一覧）。
EXCL="esp_eth;mqtt;esp_http_client;esp_http_server;esp_https_ota;esp_https_server;tcp_transport;esp-tls;wifi_provisioning;protocomm;esp_local_ctrl"

say "==== 3/4 idf.py build（$IDF_BUILD）===="
#  **参照用ビルド（fmp_loader/build）を潰さないこと。** そこは
#  build_eth_lib / idf_incflags が「esp_eth 込みのコンパイル命令」を採取する元である。
rm -rf "$PROJ/fmp3_build"
( cd "$PROJ" && idf.py -B "$IDF_BUILD" -D SDKCONFIG="$IDF_BUILD/sdkconfig" \
       -D SDKCONFIG_DEFAULTS="$PROJ/sdkconfig.defaults" \
       -D IDF_TARGET=esp32p4 -D EXCLUDE_COMPONENTS="$EXCL" build ) \
    >"$REPO/build/p4-eth-app.log" 2>&1
rc=$?
if [ $rc -ne 0 ]; then
    tail -40 "$REPO/build/p4-eth-app.log" >&2
    die "idf.py build に失敗（rc=$rc・build/p4-eth-app.log）"
fi

# ---------------------------------------------------------------- 4. 焼く前の機械検査
say "==== 4/4 リンク結果の検査（移植元 :413-594 の型）===="
MAP="$IDF_BUILD/fmp_loader.map"
[ -f "$MAP" ] || die "map が無い: $MAP"
ELF="$IDF_BUILD/fmp_loader.elf"
[ -f "$ELF" ] || die "elf が無い: $ELF"
ng=0
chk() {   # chk <説明> <条件コマンド…>
    local d="$1"; shift
    if "$@" >/dev/null 2>&1; then echo "    OK   $d"; else echo "    NG   $d" >&2; ng=$((ng+1)); fi
}
notin() { ! /usr/bin/grep -q "$1" "$MAP"; }
isin()  {   /usr/bin/grep -q "$1" "$MAP"; }

#  (1) idf_link_stubs（cfg pass3 用の weak スタブ）が最終イメージへ紛れ込んでいない
chk "idf_link_stubs が最終リンクに居ない" notin "idf_link_stubs"
#  (2)(3) IDF の lwip / esp_netif のオブジェクトがリンクされていない
chk "IDF lwip のアーカイブがリンクされていない"     notin "esp-idf/lwip/liblwip.a("
chk "IDF esp_netif のアーカイブがリンクされていない" notin "esp-idf/esp_netif/libesp_netif.a("
#  (4) lwIP の実体が自前 liblwip.a から来ている
chk "tcpip_init が自前 liblwip.a から解決" bash -c "/usr/bin/grep -q 'lwip_esp32p4_espidf/liblwip.a' '$MAP'"
#  (5) esp_eth の実体が居る（stub ではない）
for s in esp_eth_driver_install esp_eth_transmit esp_eth_update_input_path esp_eth_ioctl; do
    chk "$s が定義されている" bash -c "riscv32-esp-elf-nm '$ELF' | /usr/bin/grep -qE ' [Tt] $s\$'"
done
#  (6) esp_event は override が居て、本物は居ない
chk "esp_event_override.c がリンクされている" isin "esp_event_override.c.obj"
chk "本物の default_event_loop.c がリンクされていない" notin "default_event_loop.c.obj"
#  (7) --wrap が実際に効いている（__wrap_* が定義され __real_* の未定義が残っていない）
chk "__wrap_esp_intr_alloc が定義されている" bash -c "riscv32-esp-elf-nm '$ELF' | /usr/bin/grep -q '__wrap_esp_intr_alloc'"
chk "__real_* の未解決が残っていない" bash -c "! riscv32-esp-elf-nm -u '$ELF' | /usr/bin/grep -q '__real_'"

if [ "$ng" -ne 0 ]; then die "リンク結果の検査で $ng 件 NG"; fi

say "OK: $IDF_BUILD/fmp_loader.bin ($(stat -c%s "$IDF_BUILD/fmp_loader.bin") bytes)"
exit 0
