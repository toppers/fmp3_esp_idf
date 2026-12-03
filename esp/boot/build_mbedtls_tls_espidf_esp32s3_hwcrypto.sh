#!/bin/bash
#
#  LM-D-4（2026-08-08）: CMake preset `seam-s3-wifi-hwcrypto`（`-DA1_WPA_HWCRYPTO=ON`）
#     から呼ばれる正準ビルダ。本スクリプト自体は無改変（classic 時代のまま）。
#     詳細 非公開作業記録/20260808-lm-d4-hwcrypto-cmake/README.md。
#
#  S3(LX7) mbedtls TLS1.2クライアント層(library/ssl_*.c, x509*.c)＋https_client.c を
#  libmbedtls.a にビルドする、build_mbedtls_tls_espidf_esp32s3.sh の
#  【ハードウェア暗号(mbedtls ALT)版】。既存は無改変のまま並行出力する。
#  crypto層は build_wpa_libs_espidf_esp32s3_hwcrypto.sh が同じ
#  esp/lib/wpa_esp32s3_espidf_hwcrypto/cfg/sdkconfig.h(HWCRYPTO_SHA反映済み)を
#  再利用してビルド済み前提(先に実行しておくこと)。ここはTLS/x509差分のみ。
#  出力: esp/lib/wpa_esp32s3_espidf_hwcrypto/libmbedtls.a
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
#   冒頭で1回だけ source し、末尾 require_zero_fail/require_file/build_success で統一。
. "$REPO/esp/boot/build_check.sh"
build_guard_init "mbedtls TLS (S3, HW crypto)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
FMP3="${FMP3:-$REPO/fmp3/fmp3_core}"
FMP3_PORT="${FMP3_PORT:-$REPO/fmp3}"   # target/arch は fmp3/ 集約後 port 側
MB=$ESPIDF/components/mbedtls/mbedtls
MBPORT=$ESPIDF/components/mbedtls/port
OUT="$REPO/esp/lib/wpa_esp32s3_espidf_hwcrypto"; OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32s3-elf-gcc; AR=xtensa-esp32s3-elf-ar

#  同じhwcrypto configオーバーライドをここでも生成(build_wpa_libs...hwcrypto.shと
#  バイト同一。冪等・独立実行可能にするため重複生成する。既に生成済みでも上書き無害)。
mkdir -p "$OUT/cfg"
HWCRYPTO_SHA="${HWCRYPTO_SHA:-1}"
HWCRYPTO_AES="${HWCRYPTO_AES:-0}"
HWCRYPTO_MPI="${HWCRYPTO_MPI:-0}"
#  build_wpa_libs_espidf_esp32s3_hwcrypto.sh と同一の生成ロジック(冪等・独立実行可)。
sed_prog=""
[ "$HWCRYPTO_SHA" = 1 ] && sed_prog="$sed_prog s/^#undef CONFIG_MBEDTLS_HARDWARE_SHA\$/#define CONFIG_MBEDTLS_HARDWARE_SHA 1/;"
[ "$HWCRYPTO_AES" = 1 ] && sed_prog="$sed_prog s/^#undef CONFIG_MBEDTLS_HARDWARE_AES\$/#define CONFIG_MBEDTLS_HARDWARE_AES 1/;"
[ "$HWCRYPTO_AES" = 1 ] && sed_prog="$sed_prog s/^#define CONFIG_MBEDTLS_AES_USE_INTERRUPT.*\$/#undef CONFIG_MBEDTLS_AES_USE_INTERRUPT/;"
[ "$HWCRYPTO_MPI" = 1 ] && sed_prog="$sed_prog s/^#undef CONFIG_MBEDTLS_HARDWARE_MPI\$/#define CONFIG_MBEDTLS_HARDWARE_MPI 1/;"
[ "$HWCRYPTO_MPI" = 1 ] && sed_prog="$sed_prog s/^#define CONFIG_MBEDTLS_MPI_USE_INTERRUPT.*\$/#undef CONFIG_MBEDTLS_MPI_USE_INTERRUPT/;"
if [ -n "$sed_prog" ]; then
  sed -E "$sed_prog" "$REPO/esp/config/esp32s3/sdkconfig.h" > "$OUT/cfg/sdkconfig.h"
else
  cp "$REPO/esp/config/esp32s3/sdkconfig.h" "$OUT/cfg/sdkconfig.h"
fi
if [ "$HWCRYPTO_MPI" = 1 ] && ! grep -q '^#define CONFIG_MBEDTLS_HARDWARE_MPI ' "$OUT/cfg/sdkconfig.h"; then
  printf '\n/* S3 hwcrypto: 基底sdkconfig.h非存在の為ここで有効化 */\n#define CONFIG_MBEDTLS_HARDWARE_MPI 1\n' >> "$OUT/cfg/sdkconfig.h"
fi
echo "tls hwcrypto cfg: SHA=$HWCRYPTO_SHA AES=$HWCRYPTO_AES MPI=$HWCRYPTO_MPI"
# 2026-07-17追記(F-10・運用ハザード対策)：crypto層(build_wpa_libs_espidf_esp32s3_
# hwcrypto.sh)が直前に書いたマーカーと、本スクリプトのHWCRYPTO_*値を比較する。
# 手動実行でHWCRYPTO_*を揃え忘れた場合、crypto層(libmbedcrypto.a)とTLS層
# (libmbedtls.a)が異なるCONFIG_MBEDTLS_HARDWARE_*設定でビルドされ同一dirに
# 混在しうる(ABI不一致の恐れ)。seamスクリプト経由なら同じ値がexportされ両方に
# 伝播するため常に一致し、この警告は出ない。
CRYPTO_MARK="$OUT/cfg/.hwcrypto_flags.crypto"
if [ -f "$CRYPTO_MARK" ]; then
  WANT="SHA=$HWCRYPTO_SHA AES=$HWCRYPTO_AES MPI=$HWCRYPTO_MPI"
  GOT="$(cat "$CRYPTO_MARK")"
  if [ "$WANT" != "$GOT" ]; then
    echo "WARN: crypto層(libmbedcrypto.a)のHWCRYPTO設定($GOT)とTLS層(本スクリプト)の" \
      "設定($WANT)が不一致。同一dir($OUT)にABI不一致のライブラリが混在する恐れ。" \
      "build_wpa_libs_espidf_esp32s3_hwcrypto.shを同じHWCRYPTO_*値で再実行すること。" >&2
  fi
fi

INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32s3_espidf.txt")
INC="-I$OUT/cfg $INC"
MB_INC="-I$MB/library -I$MB/include -I$MBPORT/include -I$MBPORT/include/mbedtls"
FREERTOS_STUB="-I$REPO/esp/bt/stub/include"
FMP3_INC="$FREERTOS_STUB -I$FMP3/include -I$FMP3_PORT/target/esp32s3_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32s3 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
COMPAT="-Dshared_periph_module_t=periph_module_t -DTOPPERS_ESPIDF_SUPPLY"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP -I$REPO/esp/wifi/net -I$REPO/esp/shim $FMP3_INC $INC $MB_INC $COMPAT"

mkdir -p "$OBJ"
: > "$OUT/build_tls_err.log"; fail=0; n=0
comp() { "$CC" $CFLAGS '-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>' '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' "$MB/library/$1.c" -o "$OBJ/mbtls_$1.o" 2>>"$OUT/build_tls_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
TLS_SRCS="ssl_tls ssl_msg ssl_ciphersuites ssl_client ssl_tls12_client ssl_debug_helpers_generated x509 x509_crt"
echo "=== mbedtls 3.6.x TLS/x509 コンパイル (S3, hwcrypto=SHA:$HWCRYPTO_SHA) ==="
for s in $TLS_SRCS; do comp "$s"; done

echo "=== https_client.c コンパイル (S3) ==="
"$CC" $CFLAGS '-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>' '-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"' "$REPO/esp/wifi/net/https_client.c" -o "$OBJ/mbtls_https_client.o" 2>>"$OUT/build_tls_err.log" || { echo "  FAIL: https_client.c"; fail=$((fail+1)); }
n=$((n+1))

"$AR" rcs "$OUT/libmbedtls.a" "$OBJ"/mbtls_*.o 2>/dev/null
echo "compiled=$n fail=$fail  libmbedtls.a: $(ls -la "$OUT/libmbedtls.a" 2>/dev/null | awk '{print $5}')"
# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$fail" "$OUT/build_tls_err.log"
require_file "$OUT/libmbedtls.a" "libmbedtls.a 生成"
build_success "OK: libmbedtls.a (compiled=$n fail=$fail)"
