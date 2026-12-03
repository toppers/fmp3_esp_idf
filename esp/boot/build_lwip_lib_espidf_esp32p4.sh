#!/bin/bash
#  P4(RV32) 版: lwIP TCP/IP を esp-idf submodule(v5.5.4) 供給ソースから liblwip.a にビルドする。
#  =========================================================================================
#  段E（2026-08-15・Unit PoE-P4 の Ethernet）。
#
#  2 つの前例の合成である:
#    - 供給元と台本の作法  : esp/boot/build_lwip_lib_espidf_esp32s3.sh（本 repo・S3 版）
#    - port とフラグの中身  : P4 repo wifi_p4_module/lwip_port/build_lwip_lib.sh（読み取りのみ）
#  P4 repo 版は素の lwIP 2.2.1 を第三のリポジトリから採っていたが、本 repo は
#  **ESP-IDF only** なので submodule の components/lwip/lwip から採る。
#
#  【分担】ここでビルドするのは **lwIP 本体だけ**。FMP3 ネイティブ port
#  （sys_arch.c / fmp3_lwip_pools.c / netif_esp_eth.c）は kernel_cfg.h を参照するので
#  FMP3 側（CMake、cmake/a1_p4_stage1.cmake の A1_P4_ETH）でコンパイルする。
#
#  【ABI（必須）】最終リンクで libfmp3.a・IDF 側オブジェクトと結合するので、
#  -march/-mabi を FMP3 のチップ層（fmp3/arch/riscv_gcc/esp32p4/chip.cmake）と揃える。
#  ずれるとリンクが通らない（あるいは通っても壊れる）。
#
#  出力: esp/lib/lwip_esp32p4_espidf/liblwip.a
set -u
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
build_guard_init "lwip (P4, ESP-IDF supply)"

ESPIDF="${ESPIDF:-$REPO/esp-idf}"
LWIP="${LWIP:-$ESPIDF/components/lwip/lwip}"
PORT="${PORT:-$REPO/esp/eth/lwip_port/include}"
#
#  【段 7g】設定の**重ね書き**と、**別置きの出力**を受け取れるようにした。
#  既定は空／従来どおりなので、**指定しなければ従来とバイト同一の物が出る**
#  （段 7g で実際に建て直して sha256 が変わらないことを確かめた）。
#
#    PORT_EXTRA : `$PORT` より**先**に探索させる追加の -I。ここに `lwipopts.h` を
#                 置くと土台を上書きできる（土台＝取込み物なので編集しない。
#                 `esp/p4hosted/net/lwipopts_dns/lwipopts.h` 冒頭が理由の正本）
#    OUT_DIR    : 出力先。**設定が違う .a を同じ道に置かない**ためのもの
#                 ——同じ道に置くと、Ethernet 側（段E）が知らないうちに
#                 別設定の lwIP を掴む（「効いているように見えて中身が違う」形）
#
PORT_EXTRA="${PORT_EXTRA:-}"
OUT="${OUT_DIR:-$REPO/esp/lib/lwip_esp32p4_espidf}"
OBJ="$OUT/obj"

TC_BIN="${P4_RISCV_TOOLCHAIN:-$(ls -d "$HOME"/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20241119/riscv32-esp-elf/bin 2>/dev/null | tail -1)}"
[ -n "$TC_BIN" ] && [ -x "$TC_BIN/riscv32-esp-elf-gcc" ] \
    || { echo "riscv32-esp-elf (esp-14.2.0_20241119) が無い" >&2; exit 1; }
export PATH="$TC_BIN:$PATH"
CC=riscv32-esp-elf-gcc
AR=riscv32-esp-elf-ar

[ -d "$LWIP/src/core" ]   || { echo "lwIP ソースが無い: $LWIP/src/core（submodule 未 populate？）" >&2; exit 1; }
[ -f "$PORT/lwipopts.h" ] || { echo "lwipopts.h が無い: $PORT" >&2; exit 1; }
#  PORT_EXTRA を指定したのに lwipopts.h が無い＝**重ね書きが効かないまま通る**形。止める。
if [ -n "$PORT_EXTRA" ]; then
    [ -f "$PORT_EXTRA/lwipopts.h" ] \
        || { echo "PORT_EXTRA を指定したが lwipopts.h が無い: $PORT_EXTRA" >&2; exit 1; }
    echo "PORT_EXTRA（設定の重ね書き）: $PORT_EXTRA"
fi
echo "OUT: $OUT"

#  fmp3/arch/riscv_gcc/esp32p4/Makefile.chip:45 と同一（chip.cmake も同値）。
ARCH_FLAGS="-march=rv32imafc_zicsr_zifencei_xesppie -mabi=ilp32f -mcmodel=medany -msmall-data-limit=8 -mstrict-align -mno-save-restore -fsigned-char"
#  lwIP 本体は FMP3 ヘッダを参照しない（port の .c だけが参照する）。
INC="-I$LWIP/src/include${PORT_EXTRA:+ -I$PORT_EXTRA} -I$PORT"
#  PREFIX_MAP: ESP-IDF ソースの __FILE__ を .a へ絶対パスで焼かない（build_repo_root.sh 供給）
CFLAGS="-c $ARCH_FLAGS -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $INC"

rm -rf "$OBJ"; mkdir -p "$OBJ"

#  S3 版・P4 repo 版と同一のソース集合。各ファイルは #if LWIP_XXX で自己ガードされて
#  いるので、lwipopts.h の機能フラグで実体が絞られる。
CORE="init def dns inet_chksum ip mem memp netif pbuf raw stats sys altcp altcp_alloc altcp_tcp tcp tcp_in tcp_out timeouts udp"
IPV4="acd autoip dhcp etharp icmp igmp ip4_frag ip4 ip4_addr"
API="api_lib api_msg err if_api netbuf netdb netifapi sockets tcpip"

: > "$OUT/build_err.log"; fail=0; n=0
comp() { "$CC" $CFLAGS "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
echo "=== lwIP core (P4, ESPIDF) ==="; for f in $CORE; do comp "$LWIP/src/core/$f.c" "lw_$f"; done
echo "=== lwIP ipv4 (P4, ESPIDF) ==="; for f in $IPV4; do comp "$LWIP/src/core/ipv4/$f.c" "lw_$f"; done
echo "=== lwIP api  (P4, ESPIDF) ==="; for f in $API;  do comp "$LWIP/src/api/$f.c" "lw_$f"; done
echo "=== netif     (P4, ESPIDF) ==="; comp "$LWIP/src/netif/ethernet.c" "lw_ethernet"

#  【重要】失敗があれば liblwip.a を更新しない（古い/不完全な .a で上書きしない）。
if [ "$fail" -gt 0 ]; then
    echo "compiled=$n fail=$fail （liblwip.a は更新しない）"
    echo "--- エラー先頭 ---"; /usr/bin/grep -E "fatal error|error:" "$OUT/build_err.log" | head -20
    exit 1
fi

"$AR" rcs "$OUT/liblwip.a" "$OBJ"/lw_*.o 2>/dev/null
echo "compiled=$n fail=$fail  liblwip.a: $(ls -la "$OUT/liblwip.a" 2>/dev/null | awk '{print $5}') bytes"
require_zero_fail "$fail" "$OUT/build_err.log"
require_file "$OUT/liblwip.a" "liblwip.a 生成"
build_success "OK: liblwip.a (P4, compiled=$n fail=$fail)"
