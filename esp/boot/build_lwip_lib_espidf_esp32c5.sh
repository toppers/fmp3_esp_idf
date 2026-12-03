#!/bin/bash
#  C5(RISC-V RV32IMAC, ESP32-C5)版: lwIP TCP/IP を esp-idf submodule(v5.5.4) 供給ソースから
#  liblwip.a にビルドする。build_lwip_lib_espidf_esp32c6.sh（C6 段4 Task 2、fix round 1 済み）
#  の C5(esp32c5) 派生（計画 3 段4 Task 2、2026-09-16）。C6 との差はチップ名と、
#  C5 専用 hal_stub_include が無いこと（下の INC 参照）。
#    - 供給元と台本の作法(fail-closed / OUT_DIR差替え等) : build_lwip_lib_espidf_esp32p4.sh
#    - port の置き場所（Wi-Fi用）: esp/wifi/net/port/include/lwipopts.h。sys_arch.c は
#      FMP3側でコンパイルする（ここでは lwIP 本体だけ。P4/C6 版と同じ分担）。
#  出力: esp/lib/lwip_esp32c5_espidf/liblwip.a
set -u
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
build_guard_init "lwip (C5, ESP-IDF supply)"

ESPIDF="${ESPIDF:-$REPO/esp-idf}"
LWIP="${LWIP:-$ESPIDF/components/lwip/lwip}"
PORT="${PORT:-$REPO/esp/wifi/net/port/include}"

#  P4版と同じ重ね書き/別出力の受け皿（既定は空/従来どおり）。
PORT_EXTRA="${PORT_EXTRA:-}"
OUT="${OUT_DIR:-$REPO/esp/lib/lwip_esp32c5_espidf}"
OBJ="$OUT/obj"

#  build_wpa_libs_espidf_esp32c5.sh と同一のtoolchain固定理由（esp-14.2.0_20260121 固定）。
C5_TC_BIN="${C5_RISCV_TOOLCHAIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin}"
[ -x "$C5_TC_BIN/riscv32-esp-elf-gcc" ] \
    || { echo "riscv32-esp-elf (esp-14.2.0_20260121) が無い: $C5_TC_BIN" >&2; exit 1; }
export PATH="$C5_TC_BIN:$PATH"
CC=riscv32-esp-elf-gcc
AR=riscv32-esp-elf-ar

[ -d "$LWIP/src/core" ]   || { echo "lwIP ソースが無い: $LWIP/src/core（submodule 未 populate？）" >&2; exit 1; }
[ -f "$PORT/lwipopts.h" ] || { echo "lwipopts.h が無い: $PORT" >&2; exit 1; }
if [ -n "$PORT_EXTRA" ]; then
    [ -f "$PORT_EXTRA/lwipopts.h" ] \
        || { echo "PORT_EXTRA を指定したが lwipopts.h が無い: $PORT_EXTRA" >&2; exit 1; }
    echo "PORT_EXTRA（設定の重ね書き）: $PORT_EXTRA"
fi
echo "OUT: $OUT"

#  fmp3/arch/riscv_gcc/esp32c5/chip.cmake と同一。
ARCH_FLAGS="-march=rv32imac_zicsr_zifencei -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mstrict-align -mno-save-restore -fsigned-char"
#  lwIP 本体は FMP3 ヘッダを参照しない（port の .c だけが参照する。P4版と同じ）。
#  [Fix round 1] hal_stub_include（errno.h等のflatスタブ供給元）への-Iが抜けていた
#  （P4版build_lwip_lib_espidf_esp32p4.shを写した際、P4はこの-Iを持たないため
#  そのまま引き継いでいた）。これが無いと hal_stub/include/errno.h(flat
#  `extern int errno;`)が見つからずtoolchain既定のnewlib reentrant errno.hが使われ、
#  lwip api層(sockets.c/if_api.c)が__errno()/__getreentを参照する
#  （実測: 修正前nm -uに`__errno`/`__getreent`、修正後は`U errno`のみ）。
#  S3版build_lwip_lib_espidf_esp32s3.sh:26-31のコメントと同じ罠、同じ対処。
#  C5 には専用スタブ（C6 の esp32c6/hal_stub_include/nuttx/config.h に相当）が無い
#  （esp/config/esp32c5/sdkconfig.h は asp3 の C5 stub の写しで nuttx/config.h を
#  読まない）ので、S3/LX6 共用スタブ(esp32/hal_stub_include、errno.h等)だけを置く。
INC="-I$LWIP/src/include${PORT_EXTRA:+ -I$PORT_EXTRA} -I$PORT -I$REPO/esp/config/esp32/hal_stub_include"
CFLAGS="-c $ARCH_FLAGS -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $INC"

rm -rf "$OBJ"; mkdir -p "$OBJ"

#  S3版、P4版と同一のソース集合（各ファイルは#if LWIP_XXXで自己ガード）。
CORE="init def dns inet_chksum ip mem memp netif pbuf raw stats sys altcp altcp_alloc altcp_tcp tcp tcp_in tcp_out timeouts udp"
IPV4="acd autoip dhcp etharp icmp igmp ip4_frag ip4 ip4_addr"
API="api_lib api_msg err if_api netbuf netdb netifapi sockets tcpip"

: > "$OUT/build_err.log"; fail=0; n=0
comp() { "$CC" $CFLAGS "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
echo "=== lwIP core (C5, ESPIDF) ==="; for f in $CORE; do comp "$LWIP/src/core/$f.c" "lw_$f"; done
echo "=== lwIP ipv4 (C5, ESPIDF) ==="; for f in $IPV4; do comp "$LWIP/src/core/ipv4/$f.c" "lw_$f"; done
echo "=== lwIP api  (C5, ESPIDF) ==="; for f in $API;  do comp "$LWIP/src/api/$f.c" "lw_$f"; done
echo "=== netif/contrib (C5, ESPIDF) ==="
comp "$LWIP/src/netif/ethernet.c" "lw_ethernet"
comp "$LWIP/contrib/apps/ping/ping.c" "lw_ping"
comp "$LWIP/contrib/apps/tcpecho_raw/tcpecho_raw.c" "lw_tcpecho_raw"
comp "$LWIP/contrib/apps/udpecho_raw/udpecho_raw.c" "lw_udpecho_raw"

#  失敗があれば liblwip.a を更新しない（P4版と同じ理由。古い/不完全な.aで上書きしない）。
if [ "$fail" -gt 0 ]; then
    echo "compiled=$n fail=$fail （liblwip.a は更新しない）"
    echo "--- エラー先頭 ---"; /usr/bin/grep -E "fatal error|error:" "$OUT/build_err.log" | head -20
    exit 1
fi

"$AR" rcs "$OUT/liblwip.a" "$OBJ"/lw_*.o 2>/dev/null
echo "compiled=$n fail=$fail  liblwip.a: $(ls -la "$OUT/liblwip.a" 2>/dev/null | awk '{print $5}') bytes"
require_zero_fail "$fail" "$OUT/build_err.log"
require_file "$OUT/liblwip.a" "liblwip.a 生成"
build_success "OK: liblwip.a (C5, compiled=$n fail=$fail)"
