#!/bin/bash
#  C5(RISC-V RV32IMAC, ESP32-C5)版 mbedtls TLS1.2クライアント層(library/ssl_*.c, x509*.c)＋
#  https_client.c を libmbedtls.a にビルドする。build_mbedtls_tls_espidf_esp32c6.sh の
#  C5(esp32c5)派生（計画 3 段4 Task 2、2026-09-16。C6 との差は
#  build_wpa_libs_espidf_esp32c5.sh 冒頭と同じ = チップ名と incflags）。crypto層は
#  build_wpa_libs_espidf_esp32c5.sh が libmbedcrypto.a にビルド済み。ここはTLS/x509差分のみ。
#  出力: esp/lib/wpa_esp32c5_espidf/libmbedtls.a
set -u
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
build_guard_init "mbedtls TLS (C5, ESP-IDF supply)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"
MB=$ESPIDF/components/mbedtls/mbedtls
MBPORT=$ESPIDF/components/mbedtls/port
OUT="$REPO/esp/lib/wpa_esp32c5_espidf"; OBJ="$OUT/obj"

#  build_wpa_libs_espidf_esp32c5.sh と同一のtoolchain固定理由（esp-14.2.0_20260121）
C5_TC_BIN="${C5_RISCV_TOOLCHAIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin}"
[ -x "$C5_TC_BIN/riscv32-esp-elf-gcc" ] \
    || { echo "riscv32-esp-elf (esp-14.2.0_20260121) が無い: $C5_TC_BIN" >&2; exit 1; }
export PATH="$C5_TC_BIN:$PATH"
CC=riscv32-esp-elf-gcc; AR=riscv32-esp-elf-ar
#  2026-08-04系の教訓(S3版コメント参照): rm より前にツールが実際に起動できることを
#  確かめる(require_toolchainはbuild_check.sh側)。
require_toolchain "$CC" "$AR"

ARCH_FLAGS="-march=rv32imac_zicsr_zifencei -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mstrict-align -mno-save-restore -fsigned-char"

INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32c5_espidf.txt")
# mbedtlsソース: library/(ssl_misc.h等の内部ヘッダ) + 公開include + port(esp_config.h)
MB_INC="-I$MB/library -I$MB/include -I$MBPORT/include -I$MBPORT/include/mbedtls"
FREERTOS_STUB="-I$REPO/esp/bt/stub/include"
FMP3_INC="$FREERTOS_STUB -I$FMP3/include -I$FMP3_PORT/target/m5stampc5_gcc -I$FMP3_PORT/arch/riscv_gcc/esp32c5 -I$FMP3/arch/riscv_gcc/common -I$FMP3/arch/gcc -I$FMP3"
COMPAT="-Dshared_periph_module_t=periph_module_t -DTOPPERS_ESPIDF_SUPPLY"
CFLAGS="-c $ARCH_FLAGS -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP -I$REPO/esp/wifi/net -I$REPO/esp/shim $FMP3_INC $INC $MB_INC $COMPAT"

mkdir -p "$OBJ"
#  $OBJ は build_wpa_libs_espidf_esp32c5.sh と共用(wpa_*.o / mb_*.o / mbp_*.o が同居)。
#  消すのは本スクリプトが ar に渡す prefix（mbtls_）だけに限る(S3版と同じ理由)。
rm -f "$OUT/libmbedtls.a" "$OBJ"/mbtls_*.o
: > "$OUT/build_tls_err.log"; fail=0; n=0
comp() { "$CC" $CFLAGS '-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>' '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' "$MB/library/$1.c" -o "$OBJ/mbtls_$1.o" 2>>"$OUT/build_tls_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
# 3.6.x: x509_oid.c は無し(oid.c=libmbedcrypto側)
TLS_SRCS="ssl_tls ssl_msg ssl_ciphersuites ssl_client ssl_tls12_client ssl_debug_helpers_generated x509 x509_crt"
echo "=== mbedtls 3.6.x TLS/x509 コンパイル (C5) ==="
for s in $TLS_SRCS; do comp "$s"; done

echo "=== https_client.c コンパイル (C5) ==="
"$CC" $CFLAGS '-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>' '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' "$REPO/esp/wifi/net/https_client.c" -o "$OBJ/mbtls_https_client.o" 2>>"$OUT/build_tls_err.log" || { echo "  FAIL: https_client.c"; fail=$((fail+1)); }
n=$((n+1))

"$AR" rcs "$OUT/libmbedtls.a" "$OBJ"/mbtls_*.o
echo "compiled=$n fail=$fail  libmbedtls.a: $(ls -la "$OUT/libmbedtls.a" 2>/dev/null | awk '{print $5}')"
[ "$fail" -gt 0 ] && grep -E "fatal error|error:" "$OUT/build_tls_err.log" | sed -E 's#^[^ ]*/([^/]+\.[ch]):[0-9]+:[0-9]+:#\1:#' | sort | uniq -c | sort -rn | head -15
# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$fail" "$OUT/build_tls_err.log"
require_file "$OUT/libmbedtls.a" "libmbedtls.a 生成"
build_success "OK: libmbedtls.a (compiled=$n fail=$fail)"
