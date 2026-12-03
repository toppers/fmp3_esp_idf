#!/bin/bash
#  無印ESP32(Xtensa LX6)版: lwIP TCP/IP を liblwip.a にビルドする。
#  build_lwip_lib.sh の LX6 派生。理由は build_wpa_libs_esp32.sh と同じ：
#  S3(LX7)ツールチェーンで生成した liblwip.a は無印ESP32が実装しない FPU
#  load/store 命令(lsi/ssi)を含み、DHCP(dhcp_option_trailer)等の実行時に
#  IllegalInstruction(EXCCAUSE=0)でハングする。LX6ツールチェーンで再ビルドし
#  esp/lib/lwip_esp32 へ出力する（S3用 esp/lib/lwip は不変＝非退行）。
set -u
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
#  成否判定を fail-closed 化（2026-07-18・欠陥A「反転」修正）。旧末尾 `[ "$fail" -gt 0 ]
#   && … | head` は fail=0(成功)で rc=1・fail>0(失敗)で rc=0 と反転していた。build_check.sh を
#   冒頭で1回だけ source し（再 source は _BUILD_GUARD_ACTIVE を戻し build_success を壊す）、
#   末尾 require_zero_fail/require_file/build_success で「成功宣言時のみ exit 0」に統一。
. "$REPO/esp/boot/build_check.sh"
build_guard_init "lwip (LX6, ESP-IDF supply)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
LWIP="${LWIP:-$ESPIDF/components/lwip/lwip}"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"   # target/arch は fmp3/ 集約後 port 側
OUT="$REPO/esp/lib/lwip_esp32_espidf"
OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc     # LX6（無印ESP32）ツールチェーン
AR=xtensa-esp32-elf-ar
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32_espidf.txt")
LWIP_INC="-I$LWIP/src/include -I$LWIP/contrib/apps/ping -I$LWIP/contrib/apps/tcpecho_raw -I$REPO/esp/wifi/net -I$REPO/esp/wifi/net/port/include"
FMP3_INC="-I$FMP3/include -I$FMP3_PORT/target/esp32_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $LWIP_INC $FMP3_INC $INC -I$REPO/esp/bt/stub/include -DTOPPERS_ESPIDF_SUPPLY -Dshared_periph_module_t=periph_module_t"

mkdir -p "$OBJ"

CORE="init def dns inet_chksum ip mem memp netif pbuf raw stats sys altcp altcp_alloc altcp_tcp tcp tcp_in tcp_out timeouts udp"
IPV4="acd autoip dhcp etharp icmp igmp ip4_frag ip4 ip4_addr"
API="api_lib api_msg err if_api netbuf netdb netifapi sockets tcpip"

: > "$OUT/build_err.log"; fail=0; n=0
comp() { "$CC" $CFLAGS "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
echo "=== lwIP core (LX6) ==="; for f in $CORE; do comp "$LWIP/src/core/$f.c" "lw_$f"; done
echo "=== lwIP ipv4 (LX6) ==="; for f in $IPV4; do comp "$LWIP/src/core/ipv4/$f.c" "lw_$f"; done
echo "=== lwIP api (LX6) ==="; for f in $API; do comp "$LWIP/src/api/$f.c" "lw_$f"; done
echo "=== netif/contrib (LX6) ==="
comp "$LWIP/src/netif/ethernet.c" "lw_ethernet"
comp "$LWIP/contrib/apps/ping/ping.c" "lw_ping"
comp "$LWIP/contrib/apps/tcpecho_raw/tcpecho_raw.c" "lw_tcpecho_raw"
comp "$LWIP/contrib/apps/udpecho_raw/udpecho_raw.c" "lw_udpecho_raw"

"$AR" rcs "$OUT/liblwip.a" "$OBJ"/lw_*.o 2>/dev/null
echo "compiled=$n fail=$fail  liblwip.a: $(ls -la "$OUT/liblwip.a" 2>/dev/null | awk '{print $5}')"
# build_check.sh は冒頭で source 済み（objdump_count もそこで定義）。再 source しない。
LSI=$(objdump_count xtensa-esp32-elf-objdump "$OUT/liblwip.a" "\t(lsi|ssi|lsx|ssx)\b")
echo "liblwip lsi/ssi count (0 が理想): $LSI"
# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$fail" "$OUT/build_err.log"
require_file "$OUT/liblwip.a" "liblwip.a 生成"
build_success "OK: liblwip.a (compiled=$n fail=$fail, lsi/ssi=$LSI)"
