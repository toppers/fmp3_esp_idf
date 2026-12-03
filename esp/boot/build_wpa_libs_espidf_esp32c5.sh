#!/bin/bash
#  C5(RISC-V RV32IMAC, ESP32-C5)版: wpa_supplicant + mbedtls を esp-idf submodule(v5.5.4,
#  mbedtls 3.6.x) 供給でビルドする。build_wpa_libs_espidf_esp32c6.sh（C6 段4 Task 2、
#  fix round 1 済み）の C5(esp32c5) 派生。計画 3 段4 Task 2（2026-09-16、
#  非公開作業記録/20260915-c5-plan/stage4/README.md 2 節）。
#  C6 との差はチップ名（esp32c6 -> esp32c5: include の hal/soc/esp_rom/efuse/esp_phy/
#  esp_hw_support の C5 ディレクトリ、FMP3 の target/arch ディレクトリ）と
#  esp/boot/build_incflags_esp32c5_espidf.txt（-DCONFIG_IDF_TARGET_ESP32C5=1 を持つ。
#  esp/config/esp32c5/sdkconfig.h は asp3 の C5 stub の写しで nuttx/config.h を
#  読まないので C5 専用の hal_stub_include は無い = S3/LX6 共用の
#  esp/config/esp32/hal_stub_include だけを -I する）。toolchain/ABI は C6 と同じ
#  esp-14.2.0_20260121 / rv32imac_zicsr_zifencei/ilp32。
#  ソース一覧（WPA_SRCS/MB_CRYPTO/MB_PORT）は S3/C6 版と同一（チップ非依存の
#  esp-idf コンポーネント。asp3 esp/c5/esp_wifi_v8.cmake section 3-4 の一覧は同じ
#  集合の部分集合）。compile() は C6 fix round 1 と同じく MB_DEF/MB_USER_DEF を渡す。
#  出力: esp/lib/wpa_esp32c5_espidf/{libsupplicant,libmbedcrypto}.a
set -u
#  REPO は台本自身の位置から解決する。同時に PREFIX_MAP が定義される。
. "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)/build_repo_root.sh"
. "$REPO/esp/boot/build_check.sh"
build_guard_init "wpa_libs (C5, ESP-IDF supply)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
FMP3=${FMP3:-$REPO/fmp3/fmp3_core}
FMP3_PORT=${FMP3_PORT:-$REPO/fmp3}
WPA=$ESPIDF/components/wpa_supplicant
MB=$ESPIDF/components/mbedtls/mbedtls
MBPORT=$ESPIDF/components/mbedtls/port
OUT="$REPO/esp/lib/wpa_esp32c5_espidf"; OBJ="$OUT/obj"

#  toolchain の版を固定する（cmake/toolchain-riscv-esp32c5.cmake と同じ理由:
#  20241119 と 20260121 が同居しており、素の glob は非決定的。C5 も C6 と同じ
#  esp-idf v5.5.4 の tools.json が固定する esp-14.2.0_20260121 を使う（PLAN.md D1）。
C5_TC_BIN="${C5_RISCV_TOOLCHAIN:-$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20260121/riscv32-esp-elf/bin}"
[ -x "$C5_TC_BIN/riscv32-esp-elf-gcc" ] \
    || { echo "riscv32-esp-elf (esp-14.2.0_20260121) が無い: $C5_TC_BIN" >&2; exit 1; }
export PATH="$C5_TC_BIN:$PATH"
CC=riscv32-esp-elf-gcc; AR=riscv32-esp-elf-ar
require_toolchain "$CC" "$AR"

#  fmp3/arch/riscv_gcc/esp32c5/chip.cmake の FMP3_RISCV_MARCH/MABI と同一。lib単体ビルドなので -mcmodel 以下は
#  build_lwip_lib_espidf_esp32p4.sh の ARCH_FLAGS 流儀に倣う（specs=nano.specs
#  は最終リンク側の話でlib .oのコンパイルには不要）。
ARCH_FLAGS="-march=rv32imac_zicsr_zifencei -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mstrict-align -mno-save-restore -fsigned-char"

INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32c5_espidf.txt")
WPA_INC="-I$WPA/src -I$WPA/src/ap -I$WPA/src/common -I$WPA/src/utils -I$WPA/src/crypto -I$WPA/esp_supplicant/src -I$WPA/port/include"
# 3.6.x: 公開include/port(esp_config.h)のみ。mbedtls library/(内部ヘッダ)はwpaのbare
#  #include "common.h" を奪う(mbedtls版common.hはu8無し)ため wpa/Wi-Fi の -I には含めない。
MB_INC="-I$MB/include -I$MBPORT/include -I$MBPORT/include/mbedtls"
MB_LIB_INC="-I$MB/library"
WPA_DEF="-D__ets__ -DCONFIG_CRYPTO_MBEDTLS -DCONFIG_ECC -DCONFIG_IEEE80211W -DCONFIG_WPA3_SAE -DEAP_PEER_METHOD -DESP_PLATFORM=1 -DESP_SUPPLICANT -DESPRESSIF_USE -DIEEE8021X_EAPOL -DUSE_WPA2_TASK -DCONFIG_SHA256 -DUSE_WPS_TASK -DTOPPERS_ESP_WIFI_WPA2 -DTOPPERS_ESPIDF_SUPPLY"
#  MBEDTLS_USER_CONFIG_FILE は対の TLS層ビルド(build_mbedtls_tls_espidf_esp32c5.sh)と
#  必ず同一にする(S3版F-5と同じ理由)。
MB_DEF="-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>"
MB_USER_DEF='-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"'
#  esp_wifi_private.h(v5.5.4)はfreertos/FreeRTOS.hをincludeする(S3と同じ版差)。
#  esp/bt/stub/include/freertos/queue.h -> esp_shim_ring.h経由のマッピングは
#  チップ非依存(esp/shim, esp/bt/stubはS3/C6/C5で共用)のためS3と同じ-Iで足りる。
FREERTOS_STUB="-I$REPO/esp/bt/stub/include -I$REPO/esp/shim"
FMP3_INC="$FREERTOS_STUB -I$FMP3/include -I$FMP3_PORT/target/m5stampc5_gcc -I$FMP3_PORT/arch/riscv_gcc/esp32c5 -I$FMP3/arch/riscv_gcc/common -I$FMP3/arch/gcc -I$FMP3"
COMPAT="-Dshared_periph_module_t=periph_module_t"
CFLAGS="-c $ARCH_FLAGS -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $FMP3_INC $INC $WPA_INC $MB_INC $WPA_DEF $COMPAT"

mkdir -p "$OBJ"

#  S3/C6版と同一のソース一覧（wpa_supplicant/mbedtlsはチップ非依存のesp-idfコンポーネント）。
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

MB_CRYPTO="aes aesni aesce aria asn1parse asn1write base64 bignum bignum_core bignum_mod bignum_mod_raw block_cipher camellia ccm chacha20 chachapoly cipher cipher_wrap constant_time cmac ctr_drbg des dhm ecdh ecdsa ecjpake ecp ecp_curves ecp_curves_new entropy entropy_poll error gcm hkdf hmac_drbg lmots lms md md5 memory_buffer_alloc nist_kw oid padlock pem pk pk_ecc pk_wrap pkcs12 pkcs5 pkparse pkwrite platform platform_util poly1305 psa_crypto psa_crypto_aead psa_crypto_cipher psa_crypto_client psa_crypto_driver_wrappers_no_static psa_crypto_ecp psa_crypto_ffdh psa_crypto_hash psa_crypto_mac psa_crypto_pake psa_crypto_rsa psa_crypto_se psa_crypto_slot_management psa_crypto_storage psa_its_file psa_util ripemd160 rsa rsa_alt_helpers sha1 sha256 sha512 sha3 threading timing version version_features"
MB_PORT="esp_mem.c esp_timing.c esp_hardware.c md/esp_md.c"

fail=0; n=0
compile() { "$CC" $CFLAGS "$MB_DEF" "$MB_USER_DEF" "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
compile_mb() { "$CC" $MB_LIB_INC $CFLAGS "$MB_DEF" "$MB_USER_DEF" "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
: > "$OUT/build_err.log"
echo "=== wpa_supplicant (C5, \$ESPIDF v5.5.4) ==="
for s in $WPA_SRCS; do compile "$WPA/$s" "wpa_$(basename "$s" .c)"; done
#  tls_mbedtls.c は mbedtls内部 ssl_misc.h(library/)を要する特殊wpaファイル。
"$CC" $CFLAGS $MB_LIB_INC "$MB_DEF" "$MB_USER_DEF" "$WPA/esp_supplicant/src/crypto/tls_mbedtls.c" -o "$OBJ/wpa_tls_mbedtls.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: tls_mbedtls.c"; fail=$((fail+1)); }; n=$((n+1))
echo "=== mbedtls 3.6.x crypto (library/) ==="
for b in $MB_CRYPTO; do compile_mb "$MB/library/$b.c" "mb_$b"; done
echo "=== mbedtls 3.6.x port ==="
for s in $MB_PORT; do compile_mb "$MBPORT/$s" "mbp_$(basename "$s" .c)"; done

"$AR" rcs "$OUT/libsupplicant.a" "$OBJ"/wpa_*.o 2>/dev/null
"$AR" rcs "$OUT/libmbedcrypto.a" "$OBJ"/mb_*.o "$OBJ"/mbp_*.o 2>/dev/null
echo "compiled=$n fail=$fail"
echo "libsupplicant.a: $(ls -la "$OUT/libsupplicant.a" 2>/dev/null | awk '{print $5}')  libmbedcrypto.a: $(ls -la "$OUT/libmbedcrypto.a" 2>/dev/null | awk '{print $5}')"
echo "--- 失敗ファイルのエラー種別(distinct) ---"
grep -E "fatal error:|error:" "$OUT/build_err.log" | sed -E 's#^[^ ]*/([^/]+\.[ch]):[0-9]+:[0-9]+:#\1:#' | sed -E "s/'[^']*'/'X'/g" | sort | uniq -c | sort -rn | head -25
# ---- 成否判定（build_success を通ったときだけ exit 0）----
require_zero_fail "$fail" "$OUT/build_err.log"
require_file "$OUT/libsupplicant.a" "libsupplicant.a 生成"
require_file "$OUT/libmbedcrypto.a" "libmbedcrypto.a 生成"
build_success "OK: libsupplicant.a + libmbedcrypto.a (compiled=$n fail=$fail)"
