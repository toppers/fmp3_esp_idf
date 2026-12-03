#!/bin/bash
#  無印ESP32(LX6) mbedtls TLS1.2クライアント層(library/ssl_*.c, x509*.c)＋https_client.c を
#  libmbedtls.a にビルドする。build_mbedtls_tls_esp32.sh($HAL 4.0.0/tf-psa)の $ESPIDF(3.6.x)派生。
#  crypto層は build_wpa_libs_espidf_esp32.sh が libmbedcrypto.a にビルド済み。ここはTLS/x509差分のみ。
#  3.6.x: tf-psa無し。x509_oid.c は無し(oid.cで代替=libmbedcrypto側)。TLS機能有効化は esp_config.h、
#  MBEDTLS_FS_IO は MBEDTLS_USER_CONFIG_FILE(esp/wifi/net/mbedtls_user_config.h)で #undef。
#  出力: esp/lib/wpa_esp32_espidf/libmbedtls.a
set -u
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
#  成否判定を fail-closed 化する（build_check.sh 冒頭の設計コメント参照）。
#  従来この lib 系スクリプトは末尾が objdump の echo で終わっており、何件コンパイルに
#  失敗しても・.a が1つもできなくても exit 0（呼び出し元へ失敗が伝わらない「常に成功」
#  欠陥）だった。build_guard_init で「build_success を通らない終了は非0」を構造的に保証する。
#  build_check.sh は再 source すると _BUILD_GUARD_ACTIVE 等が 0 に戻り build_success が
#    exit 91 になるため、必ず「冒頭で1回だけ」source する（後段の objdump_count もこれで定義）。
. "$REPO/esp/boot/build_check.sh"
build_guard_init "mbedtls TLS (LX6, ESP-IDF supply)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"   # target/arch は fmp3/ 集約後 port 側
MB=$ESPIDF/components/mbedtls/mbedtls
MBPORT=$ESPIDF/components/mbedtls/port
OUT="$REPO/esp/lib/wpa_esp32_espidf"; OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc; AR=xtensa-esp32-elf-ar
#  2026-08-04: 後段の `rm -f "$OUT/libmbedtls.a" ...` は無条件実行（コンパイル成否を
#  見ない）ため、rm より前にツールが実際に起動できることを確かめる
#  （build_check.sh の require_toolchain 冒頭コメント参照）。
require_toolchain "$CC" "$AR"
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32_espidf.txt")
# mbedtlsソース: library/(ssl_misc.h等の内部ヘッダ) + 公開include + port(esp_config.h)
MB_INC="-I$MB/library -I$MB/include -I$MBPORT/include -I$MBPORT/include/mbedtls"
FREERTOS_STUB="-I$REPO/esp/bt/stub/include"
FMP3_INC="$FREERTOS_STUB -I$FMP3/include -I$FMP3_PORT/target/esp32_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
COMPAT="-Dshared_periph_module_t=periph_module_t -DTOPPERS_ESPIDF_SUPPLY"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP -I$REPO/esp/wifi/net -I$REPO/esp/shim $FMP3_INC $INC $MB_INC $COMPAT"

mkdir -p "$OBJ"
#  書庫と中間 .o は毎回作り直す（build_sdspi_lib_espidf_esp32s3.sh と同じ理由）。
#  `ar rcs` は**追加／置換**であって作り直しではないため、ソース一覧($TLS_SRCS)から
#  外したファイルの .o が $OBJ に残り、毎回 glob で拾われて書庫に居座り続ける。
#  $OBJ は build_wpa_libs_espidf_esp32.sh と**共用**（wpa_*.o / mb_*.o / mbp_*.o が同居）
#  なので、消すのは本スクリプトが ar に渡す prefix（mbtls_）だけに限る。
rm -f "$OUT/libmbedtls.a" "$OBJ"/mbtls_*.o
: > "$OUT/build_tls_err.log"; fail=0; n=0
#  <mbedtls/esp_config.h>の<>はeval経由だとシェルリダイレクトになるため、定義は単一引用符で直接渡す
comp() { "$CC" $CFLAGS '-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>' '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' "$MB/library/$1.c" -o "$OBJ/mbtls_$1.o" 2>>"$OUT/build_tls_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
# 3.6.x: x509_oid.c は無し(oid.c=libmbedcrypto側)
TLS_SRCS="ssl_tls ssl_msg ssl_ciphersuites ssl_client ssl_tls12_client ssl_debug_helpers_generated x509 x509_crt"
echo "=== mbedtls 3.6.x TLS/x509 コンパイル (LX6) ==="
for s in $TLS_SRCS; do comp "$s"; done

echo "=== https_client.c コンパイル (LX6) ==="
"$CC" $CFLAGS '-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>' '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' "$REPO/esp/wifi/net/https_client.c" -o "$OBJ/mbtls_https_client.o" 2>>"$OUT/build_tls_err.log" || { echo "  FAIL: https_client.c"; fail=$((fail+1)); }
n=$((n+1))

#  ar の 2>/dev/null は外した。.o が1つも無い等の ar 自身の失敗まで隠していたため。
"$AR" rcs "$OUT/libmbedtls.a" "$OBJ"/mbtls_*.o
echo "compiled=$n fail=$fail  libmbedtls.a: $(ls -la "$OUT/libmbedtls.a" 2>/dev/null | awk '{print $5}')"
[ "$fail" -gt 0 ] && grep -E "fatal error|error:" "$OUT/build_tls_err.log" | sed -E 's#^[^ ]*/([^/]+\.[ch]):[0-9]+:[0-9]+:#\1:#' | sort | uniq -c | sort -rn | head -15
# build_check.sh は冒頭で source 済み（objdump_count もそこで定義）。再 source しない。
SALT=$(objdump_count xtensa-esp32s3-elf-objdump "$OUT/libmbedtls.a" "\t(salt|saltu)\b")
LSI=$(objdump_count xtensa-esp32s3-elf-objdump "$OUT/libmbedtls.a" "\t(lsi|ssi|lsx|ssx)\b")
echo "libmbedtls salt/saltu (0が理想): $SALT   lsi/ssi (0が理想): $LSI"
# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$fail" "$OUT/build_tls_err.log"
require_file "$OUT/libmbedtls.a" "libmbedtls.a 生成"
build_success "OK: libmbedtls.a (compiled=$n fail=$fail, salt/saltu=$SALT lsi/ssi=$LSI)"
