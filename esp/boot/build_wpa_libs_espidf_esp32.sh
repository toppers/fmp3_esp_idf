#!/bin/bash
#  無印ESP32(LX6) wpa_supplicant + mbedtls を esp-idf submodule(v5.5.4, mbedtls 3.6.x)
#  供給でビルドする。build_wpa_libs_esp32.sh($HAL mbedtls 4.0.0/tf-psa-crypto)の$ESPIDF派生。
#  段階3(最難関): mbedtls 4.0.0(tf-psa分離) → 3.6.x(classic, library/一括)。
#   - MB source: tf-psa-crypto/{core,drivers/builtin} → library/ の crypto subset
#   - config: -DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>(ESP-IDF port)、TF_PSA_*は廃止
#   - ソフト暗号(builtin C)方針を維持: vendored sdkconfig が CONFIG_MBEDTLS_HARDWARE_* #undef
#     ＝esp_config.hが _ALT を無効化 → lsi/ssi=0(LX6 FPU命令混入なし)を維持
#  出力: esp/lib/wpa_esp32_espidf/{libsupplicant,libmbedcrypto}.a
set -u
#  REPO は台本自身の位置から解決する（2026-08-06・$HOME ハードコード廃止）。
#  環境変数 REPO による上書きは残る。解決できなければ即 exit（fail-closed。
#    $HOME/TOPPERS/esp32_s3 へ黙って落ちない）。
#  同時に PREFIX_MAP（-fmacro-prefix-map）が定義される。CFLAGS に入れること
#    ＝ ESP-IDF ソースの __FILE__ が .a/.bin に絶対パスで焼かれるのを防ぐ。
#    経緯・理由は build_repo_root.sh 冒頭。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
#  成否判定を fail-closed 化する（build_check.sh 冒頭の設計コメント参照）。
#  従来この lib 系スクリプトは末尾が `grep ... | head` で、fail の値と無関係に
#  head の rc=0 がスクリプトの終了ステータスになり、何件コンパイルに失敗しても
#  exit 0（呼び出し元へ失敗が伝わらない「常に成功」欠陥）だった。build_guard_init で
#  「build_success を通らない終了は非0」を構造的に保証する。
#  build_check.sh は再 source すると _BUILD_GUARD_ACTIVE 等が 0 に戻り build_success が
#    exit 91 になるため、必ず「冒頭で1回だけ」source する（後段の objdump_count もこれで定義）。
. "$REPO/esp/boot/build_check.sh"
build_guard_init "wpa_libs (LX6, ESP-IDF supply)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
FMP3=${FMP3:-$REPO/fmp3/fmp3_core}
FMP3_PORT=${FMP3_PORT:-$REPO/fmp3}
WPA=$ESPIDF/components/wpa_supplicant
MB=$ESPIDF/components/mbedtls/mbedtls
MBPORT=$ESPIDF/components/mbedtls/port
OUT="$REPO/esp/lib/wpa_esp32_espidf"; OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32-elf-gcc; AR=xtensa-esp32-elf-ar
INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32_espidf.txt")
WPA_INC="-I$WPA/src -I$WPA/src/ap -I$WPA/src/common -I$WPA/src/utils -I$WPA/src/crypto -I$WPA/esp_supplicant/src -I$WPA/port/include"
# 3.6.x: 公開include/port(esp_config.h)のみ。mbedtls library/(内部ヘッダ, common.h等)は
#  wpaの bare #include "common.h" を奪う(mbedtls版common.hはu8無し)ため wpa/Wi-Fi の -I には
#  含めない。mbedtlsソースのコンパイル時だけ MB_LIB_INC で library/ を先頭に付ける。
MB_INC="-I$MB/include -I$MBPORT/include -I$MBPORT/include/mbedtls"
MB_LIB_INC="-I$MB/library"
#
#  ★診断ビルド（既定 OFF・2026-09-19）
#
#  S3 版（build_wpa_libs_espidf_esp32s3.sh）と同じ理由・同じ形。supplicant の
#  wpa_printf は `DEBUG_PRINT` で囲われており、出荷ビルドは定義していないので
#  診断が 1 行も入らない。`-DLOG_LOCAL_LEVEL` も同時に上げないと DEBUG 行は
#  コンパイル時に落ちる。出力先を _dbg へ分けて出荷物と混ざらないようにする。
#
WPA_DEBUG_DEF=""
if [ "${WPA_DEBUG_PRINT:-0}" = "1" ]; then
    WPA_DEBUG_DEF="-DDEBUG_PRINT -DLOG_LOCAL_LEVEL=ESP_LOG_DEBUG"
    OUT="${OUT}_dbg"; OBJ="$OUT/obj"
    echo "[wpa] 診断ビルド: DEBUG_PRINT 有効・出力 $OUT"
fi
WPA_DEF="$WPA_DEBUG_DEF -D__ets__ -DCONFIG_CRYPTO_MBEDTLS -DCONFIG_ECC -DCONFIG_IEEE80211W -DCONFIG_WPA3_SAE -DEAP_PEER_METHOD -DESP_PLATFORM=1 -DESP_SUPPLICANT -DESPRESSIF_USE -DIEEE8021X_EAPOL -DUSE_WPA2_TASK -DCONFIG_SHA256 -DUSE_WPS_TASK -DTOPPERS_ESP_WIFI_WPA2 -DTOPPERS_ESPIDF_SUPPLY"
#  MBEDTLS_USER_CONFIG_FILE は対の TLS層ビルドと必ず同一にする(F-5)。crypto層だけ
#  user_config を欠くと両層で mbedtls コンフィグが食い違ったままリンクされる。
#  user_config の #undef のうち MBEDTLS_FS_IO / MBEDTLS_PSA_ITS_FILE_C /
#  MBEDTLS_PSA_CRYPTO_STORAGE_C は crypto層にも効く(pkparse.c/psa_its_file.c/
#  psa_crypto_storage.c)。現状は構造体レイアウト差を生まない(関数の有無だけ)ため
#  実害は無いが、user_config に crypto系マクロを足した瞬間にサイレントABI破壊に
#  なるため、両層へ同一定義を渡して構造的に塞ぐ。
#  ($MB_DEF/$MB_USER_DEF は <> や "" を含むため必ず個別にクォートして渡す)
MB_DEF="-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>"
MB_USER_DEF='-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"'
# $ESPIDF v5.5.4 の esp_wifi_private.h は freertos/FreeRTOS.h を include する($HAL版は非include=版差)。
#   repo の freertos shim(esp/bt/stub/include/freertos/)をパスに追加して解決する。
#  2026-08-06（0-7 の前提）: **`-I$REPO/esp/shim` を足した。**
#   `esp/bt/stub/include/freertos/queue.h:47` は写像先の実体宣言として
#   `#include "esp_shim_ring.h"` を持つ（`esp/shim/esp_shim_ring.h`）。これは
#   `928c9de`（BT のキューをリングへ移した段, 2026-08-04）で入った。
#   この台本は stub の include だけを渡していたので、**それ以来 HEAD から
#     ビルドできなくなっていた**——実測（2026-08-06・修正前）:
#     `compiled=147 fail=59`, エラー種別 distinct 1 種
#     `queue.h: fatal error: esp_shim_ring.h: No such file or directory`, rc=1。
#   それでも `.a` は生成されていた（`ar rcs` が `$OBJ` に残る**古い `.o`** を
#     再アーカイブするため）＝ `esp/lib/wpa_*` は 928c9de 以前の stale 成果物だった。
#   同じ流儀は既に隣に在る: `build_mbedtls_tls_espidf_esp32{,s3}.sh` の CFLAGS は
#     `-I$REPO/esp/wifi/net -I$REPO/esp/shim` を持つ。
#   記録: `非公開作業記録/20260806-golden-retake/`（発見は `20260806-abspath-independence` §6-1）。
FREERTOS_STUB="-I$REPO/esp/bt/stub/include -I$REPO/esp/shim"
# ※lib単体ビルドはFMP3生成ヘッダ(sdkconfig/kernel_cfg)を要するのみ＝供給非依存。既存wifiビルドdirを使う。
FMP3_INC="$FREERTOS_STUB -I$FMP3/include -I$FMP3_PORT/target/esp32_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
COMPAT="-Dshared_periph_module_t=periph_module_t"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $FMP3_INC $INC $WPA_INC $MB_INC $WPA_DEF $COMPAT"

mkdir -p "$OBJ"

WPA_SRCS="
src/ap/ap_config.c src/ap/ieee802_11.c src/ap/comeback_token.c src/ap/pmksa_cache_auth.c src/ap/sta_info.c src/ap/wpa_auth_ie.c src/ap/wpa_auth.c
src/common/dragonfly.c src/common/sae.c src/common/wpa_common.c src/common/bss.c src/common/scan.c src/common/ieee802_11_common.c
src/crypto/aes-ccm.c src/crypto/aes-gcm.c src/crypto/aes-unwrap.c src/crypto/aes-wrap.c src/crypto/ccmp.c src/crypto/crypto_ops.c src/crypto/des-internal.c src/crypto/dh_groups.c src/crypto/rc4.c src/crypto/sha1-prf.c src/crypto/sha256-kdf.c src/crypto/sha256-prf.c src/crypto/aes-siv.c
src/eap_peer/chap.c src/eap_peer/eap_common.c src/eap_peer/eap_mschapv2.c src/eap_peer/eap_peap_common.c src/eap_peer/eap_peap.c src/eap_peer/eap_tls_common.c src/eap_peer/eap_tls.c src/eap_peer/eap_ttls.c src/eap_peer/eap.c src/eap_peer/mschapv2.c
src/rsn_supp/pmksa_cache.c src/rsn_supp/wpa_ie.c src/rsn_supp/wpa.c
src/utils/base64.c src/utils/bitfield.c src/utils/common.c src/utils/ext_password.c src/utils/json.c src/utils/uuid.c src/utils/wpa_debug.c src/utils/wpabuf.c
port/eloop.c port/os_xtensa.c
esp_supplicant/src/esp_common.c esp_supplicant/src/esp_hostap.c esp_supplicant/src/esp_wpa_main.c esp_supplicant/src/esp_wpa3.c esp_supplicant/src/esp_wpas_glue.c esp_supplicant/src/esp_owe.c esp_supplicant/src/esp_scan.c esp_supplicant/src/esp_wps.c
esp_supplicant/src/crypto/crypto_mbedtls-bignum.c esp_supplicant/src/crypto/crypto_mbedtls-ec.c esp_supplicant/src/crypto/crypto_mbedtls-rsa.c esp_supplicant/src/crypto/crypto_mbedtls.c
"

#  mbedtls 3.6.x crypto subset (library/。x509/ssl/tls/net/debug/mpsはlibmbedtls側で扱う)
MB_CRYPTO="aes aesni aesce aria asn1parse asn1write base64 bignum bignum_core bignum_mod bignum_mod_raw block_cipher camellia ccm chacha20 chachapoly cipher cipher_wrap constant_time cmac ctr_drbg des dhm ecdh ecdsa ecjpake ecp ecp_curves ecp_curves_new entropy entropy_poll error gcm hkdf hmac_drbg lmots lms md md5 memory_buffer_alloc nist_kw oid padlock pem pk pk_ecc pk_wrap pkcs12 pkcs5 pkparse pkwrite platform platform_util poly1305 psa_crypto psa_crypto_aead psa_crypto_cipher psa_crypto_client psa_crypto_driver_wrappers_no_static psa_crypto_ecp psa_crypto_ffdh psa_crypto_hash psa_crypto_mac psa_crypto_pake psa_crypto_rsa psa_crypto_se psa_crypto_slot_management psa_crypto_storage psa_its_file psa_util ripemd160 rsa rsa_alt_helpers sha1 sha256 sha512 sha3 threading timing version version_features"
#  ESP-IDF mbedtls port(3.6.x, software暗号なので最小: mem/timing/hardware)。
#  esp_platform_time.c は mbedtls_time(TLS証明書時刻)用でWPA2 crypto不要＋struct timespec/
#  CLOCK_MONOTONIC(POSIX)未提供のため除外。TLS(HTTPS)側で必要なら別途扱う。
MB_PORT="esp_mem.c esp_timing.c esp_hardware.c md/esp_md.c"

fail=0; n=0
#  wpa: MB library/ を含めない($CFLAGS)＝bare common.h はwpa版に解決
compile() { "$CC" $CFLAGS "$MB_DEF" "$MB_USER_DEF" "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
#  mbedtls: MB_LIB_INC(library/)を先頭に付ける＝bare common.h はmbedtls版に解決
compile_mb() { "$CC" $MB_LIB_INC $CFLAGS "$MB_DEF" "$MB_USER_DEF" "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
: > "$OUT/build_err.log"
echo "=== wpa_supplicant (LX6, \$ESPIDF v5.5.4) ==="
for s in $WPA_SRCS; do compile "$WPA/$s" "wpa_$(basename "$s" .c)"; done
#  tls_mbedtls.c は mbedtls内部 ssl_misc.h(library/)を要する特殊wpaファイル。
#  WPA_INCの後に library/ を付ける(bare common.h=wpa版, ssl_misc.h=mbedtls版で両立)。
"$CC" $CFLAGS $MB_LIB_INC "$MB_DEF" "$MB_USER_DEF" "$WPA/esp_supplicant/src/crypto/tls_mbedtls.c" -o "$OBJ/wpa_tls_mbedtls.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: tls_mbedtls.c"; fail=$((fail+1)); }; n=$((n+1))
echo "=== mbedtls 3.6.x crypto (library/) ==="
for b in $MB_CRYPTO; do compile_mb "$MB/library/$b.c" "mb_$b"; done
echo "=== mbedtls 3.6.x port ==="
for s in $MB_PORT; do compile_mb "$MBPORT/$s" "mbp_$(basename "$s" .c)"; done

"$AR" rcs "$OUT/libsupplicant.a" "$OBJ"/wpa_*.o 2>/dev/null
"$AR" rcs "$OUT/libmbedcrypto.a" "$OBJ"/mb_*.o "$OBJ"/mbp_*.o 2>/dev/null
echo "compiled=$n fail=$fail"
echo "libsupplicant.a: $(ls -la "$OUT/libsupplicant.a" 2>/dev/null | awk '{print $5}')  libmbedcrypto.a: $(ls -la "$OUT/libmbedcrypto.a" 2>/dev/null | awk '{print $5}')"
# build_check.sh は冒頭で source 済み（objdump_count もそこで定義）。再 source しない。
LSI=$(objdump_count "$(dirname "$(command -v $CC)")/xtensa-esp32-elf-objdump" "$OUT/libmbedcrypto.a" "\t(lsi|ssi|lsx|ssx)\b")
echo "libmbedcrypto lsi/ssi (0が必須): $LSI"
echo "--- 失敗ファイルのエラー種別(distinct) ---"
grep -E "fatal error:|error:" "$OUT/build_err.log" | sed -E 's#^[^ ]*/([^/]+\.[ch]):[0-9]+:[0-9]+:#\1:#' | sed -E "s/'[^']*'/'X'/g" | sort | uniq -c | sort -rn | head -25
# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$fail" "$OUT/build_err.log"
require_file "$OUT/libsupplicant.a" "libsupplicant.a 生成"
require_file "$OUT/libmbedcrypto.a" "libmbedcrypto.a 生成"
build_success "OK: libsupplicant.a + libmbedcrypto.a (compiled=$n fail=$fail, lsi/ssi=$LSI)"
