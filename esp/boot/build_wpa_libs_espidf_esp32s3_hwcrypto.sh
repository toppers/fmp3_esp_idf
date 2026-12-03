#!/bin/bash
#
#  LM-D-4（2026-08-08）: CMake preset `seam-s3-wifi-hwcrypto`（`-DA1_WPA_HWCRYPTO=ON`）
#     から呼ばれる正準ビルダ。本スクリプト自体は無改変（classic 時代のまま）。
#     詳細 非公開作業記録/20260808-lm-d4-hwcrypto-cmake/README.md。
#
#  S3(LX7) wpa_supplicant + mbedtls を esp-idf submodule(v5.5.4, mbedtls 3.6.x)供給で
#  ビルドする、build_wpa_libs_espidf_esp32s3.sh の【ハードウェア暗号(mbedtls ALT)版】。
#  既存(build_wpa_libs_espidf_esp32s3.sh)は無改変のまま、本スクリプトが並行の出力先
#  (esp/lib/wpa_esp32s3_espidf_hwcrypto)へ別ビルドする(非回帰・切替可能)。
#
#  段階1(SHA): CONFIG_MBEDTLS_HARDWARE_SHA を既定で有効化。SHA1/256/512の実体は
#  esp-idf mbedtls/port/sha/core/{esp_sha1,esp_sha256,esp_sha512}.c(無改変) +
#  esp-idf hal/sha_hal.c(無改変、レジスタ直叩き) + esp/wifi/hal_src/esp_sha_hwcrypto_glue.c
#  (新規、DMA/GDMA不使用のブロックモードのみ下請け)。
#  clock: esp-idf esp_security/src/esp_crypto_periph_clk.c(無改変)。実体は
#  esp/wifi/hal_src/periph_ctrl.c(既存WiFi/BT移行のperiph_rcc_enter/exitシム、流用のみ)。
#  lock: esp-idf esp_security/src/esp_crypto_lock.c(無改変、newlib _lock_t経由)。
#  実体は esp/shim/esp_shim_libc.c の _lock_acquire/_lock_release
#  (esp_shim_mutex_*、FMP3の本物のミューテックス。phy_init.cの既存パターンと同じ)。
#
#  AES/MPIは段階2/3で HWCRYPTO_AES=1 / HWCRYPTO_MPI=1 環境変数で追加予定(既定は
#  HWCRYPTO_AES=0/HWCRYPTO_MPI=0=常にソフトウェアのまま)。
#  2026-07-17訂正(F-10)：上記「未実装」はAESについては陳腐化していた。実測で
#  確認：HWCRYPTO_AES=1でビルドすると esp-idf の port/aes/block(非DMA) +
#  aes/esp_aes_{common,gcm,xts}.c + hal/aes_hal.c（いずれも無改変）が
#  カスタムglue無しでコンパイル成功する（compiled=160 fail=0、SHA同様の
#  自前DMA代替glueは不要だった＝upstream側が既に非DMA block実装を持つため）。
#  ただし**seam Wi-Fiビルド側は既定でHWCRYPTO_AES=0のまま**であり、AESハード
#  ウェア経路はどのshipped構成でもリンク・実機検証されていない（コンパイル
#  成功の確認のみ）。MPIは未検証（本追記時点で未実施）。
#  レイテンシ特性（F-10、AES stage2を有効化する場合の既知の設計・upstream由来
#  でcorrectness問題ではない）：esp-idf port/aes/block（非DMA）はAES演算中
#  スピンロック（割込み禁止）を保持したまま最大1レコード（mbedtls GCM/XTS等の
#  1回の暗号化単位、最大~16KB）を処理する。この間、当該コアの割込みは禁止
#  されたままになる（tick/IPI等が最大~16KB分の遅延を受けうる）。これはupstream
#  ESP-IDFの非DMA構成と同一の特性であり、本ポート固有の不具合ではない。
#  2026-07-17追記(F-10・実装時の注意)：ESP32-S3のAESハードウェアはAES-192を
#  サポートしない。upstream ESP-IDF v5.5のmbedtls AES ALT実装はAES-192鍵長で
#  エラーを返す（SWフォールバック無し、upstream仕様どおり）。TLS/WPA(WPA2/WPA3)の
#  実運用ではAES-192は使われない（AES-128/256が実質全て）ため実害は無い見込みだが、
#  段階2実装時にAES-192を要求する経路（証明書のcipher指定等）が万一あればエラー
#  終了する点を仕様として文書化しておく。
#
#  出力: esp/lib/wpa_esp32s3_espidf_hwcrypto/{libsupplicant,libmbedcrypto}.a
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
. "$REPO/esp/boot/build_check.sh"
build_guard_init "wpa_libs (S3, HW crypto, ESP-IDF supply)"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
FMP3=${FMP3:-$REPO/fmp3/fmp3_core}
FMP3_PORT=${FMP3_PORT:-$REPO/fmp3}
WPA=$ESPIDF/components/wpa_supplicant
MB=$ESPIDF/components/mbedtls/mbedtls
MBPORT=$ESPIDF/components/mbedtls/port
SEC=$ESPIDF/components/esp_security
HAL=$ESPIDF/components/hal
OUT="$REPO/esp/lib/wpa_esp32s3_espidf_hwcrypto"; OBJ="$OUT/obj"
export PATH="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14*/xtensa-esp-elf/bin | tail -1):$PATH"
CC=xtensa-esp32s3-elf-gcc; AR=xtensa-esp32s3-elf-ar
mkdir -p "$OUT/cfg" "$OBJ"

#  ハードウェア暗号configオーバーライド: 既存sdkconfig.h(無改変)から
#  CONFIG_MBEDTLS_HARDWARE_{SHA,AES,MPI}を段ごとに #undef -> #define へ書き換えた
#  派生を生成。-Iでこのディレクトリを本来のesp/config/esp32s3より前に置くことで、
#  esp_config.h内の #include "sdkconfig.h" が本派生を先に解決する。
#    HWCRYPTO_SHA=1(既定)  段階1: SHA1/256/512 ALT
#    HWCRYPTO_AES=1        段階2: AES ALT(非DMA blockモード)+GCM ALT(partial-hw、DMA不使用)
#    HWCRYPTO_MPI=1        段階3: MPI(RSA/bignum) ALT polling(CONFIG_MBEDTLS_MPI_USE_INTERRUPT無効維持)
#  各段は個別にトグル可能(ソフト暗号fallbackを維持)。
HWCRYPTO_SHA="${HWCRYPTO_SHA:-1}"
HWCRYPTO_AES="${HWCRYPTO_AES:-0}"
HWCRYPTO_MPI="${HWCRYPTO_MPI:-0}"
sed_prog=""
[ "$HWCRYPTO_SHA" = 1 ] && sed_prog="$sed_prog s/^#undef CONFIG_MBEDTLS_HARDWARE_SHA\$/#define CONFIG_MBEDTLS_HARDWARE_SHA 1/;"
[ "$HWCRYPTO_AES" = 1 ] && sed_prog="$sed_prog s/^#undef CONFIG_MBEDTLS_HARDWARE_AES\$/#define CONFIG_MBEDTLS_HARDWARE_AES 1/;"
#  AES非DMA/非ISR堅持: 基底sdkconfig.hは CONFIG_MBEDTLS_AES_USE_INTERRUPT=1(DMA用ISR)。
#  block(非DMA)版esp_aes.cは割込み不要だが、esp_aes_common.cのesp_aes_init()が
#  SOC_AES_SUPPORT_DMA && AES_USE_INTERRUPT時に esp_aes_intr_alloc()(未配線ISR)を呼ぶ。
#  AES有効時はこれを #undef へ倒し、ISR配線を回避する(ミッション方針=非DMA/ISR回避)。
[ "$HWCRYPTO_AES" = 1 ] && sed_prog="$sed_prog s/^#define CONFIG_MBEDTLS_AES_USE_INTERRUPT.*\$/#undef CONFIG_MBEDTLS_AES_USE_INTERRUPT/;"
[ "$HWCRYPTO_MPI" = 1 ] && sed_prog="$sed_prog s/^#undef CONFIG_MBEDTLS_HARDWARE_MPI\$/#define CONFIG_MBEDTLS_HARDWARE_MPI 1/;"
#  MPI polling堅持: CONFIG_MBEDTLS_MPI_USE_INTERRUPT は既定で未定義(=polling)。
#  万一将来sdkconfig.hで有効化されてもISR配線を避けるため、hwcrypto MPI有効時は
#  明示的に #undef のまま維持する(#define行があれば #undef へ倒す。無ければ無害)。
[ "$HWCRYPTO_MPI" = 1 ] && sed_prog="$sed_prog s/^#define CONFIG_MBEDTLS_MPI_USE_INTERRUPT.*\$/#undef CONFIG_MBEDTLS_MPI_USE_INTERRUPT/;"
if [ -n "$sed_prog" ]; then
  sed -E "$sed_prog" "$REPO/esp/config/esp32s3/sdkconfig.h" > "$OUT/cfg/sdkconfig.h"
else
  cp "$REPO/esp/config/esp32s3/sdkconfig.h" "$OUT/cfg/sdkconfig.h"
fi
#  sdkconfig.hに元々存在しないCONFIG_*はsed置換で拾えないため末尾へ追記(冪等)。
#  CONFIG_MBEDTLS_HARDWARE_MPIは基底sdkconfig.hに#undefすら無い(SHA/AESはある)。
#  esp_config.hの #include "sdkconfig.h" 後に評価されるので末尾追記で有効化される。
append_cfg() {  # $1=CONFIG名 $2=1/0(有効)
  grep -q "^#define $1 " "$OUT/cfg/sdkconfig.h" && return 0
  if [ "$2" = 1 ]; then
    printf '\n/* S3 hwcrypto: 基底sdkconfig.h非存在の為ここで有効化 */\n#define %s 1\n' "$1" >> "$OUT/cfg/sdkconfig.h"
  fi
}
[ "$HWCRYPTO_MPI" = 1 ] && append_cfg CONFIG_MBEDTLS_HARDWARE_MPI 1
echo "hwcrypto cfg: SHA=$HWCRYPTO_SHA AES=$HWCRYPTO_AES MPI=$HWCRYPTO_MPI -> HW#define: SHA=$(grep -c '^#define CONFIG_MBEDTLS_HARDWARE_SHA' "$OUT/cfg/sdkconfig.h") AES=$(grep -c '^#define CONFIG_MBEDTLS_HARDWARE_AES' "$OUT/cfg/sdkconfig.h") MPI=$(grep -c '^#define CONFIG_MBEDTLS_HARDWARE_MPI' "$OUT/cfg/sdkconfig.h")  MPI_USE_INTERRUPT#define=$(grep -c '^#define CONFIG_MBEDTLS_MPI_USE_INTERRUPT' "$OUT/cfg/sdkconfig.h")"
# 2026-07-17追記(F-10・運用ハザード対策)：本スクリプト(crypto層/libmbedcrypto.a)と
# build_mbedtls_tls_espidf_esp32s3_hwcrypto.sh(TLS層/libmbedtls.a)は同一出力dir
# ($OUT)のcfg/sdkconfig.hを個別のHWCRYPTO_*既定値で独立に再生成する。手動実行で
# HWCRYPTO_*を揃えずに両方を実行すると、crypto層とTLS層が異なるCONFIG_MBEDTLS_
# HARDWARE_*設定でビルドされたライブラリが同一dirに混在しうる(ABI不一致の恐れ)。
# seamスクリプト(build_seam_s3_wifi_espidf_esp32s3_hwcrypto.sh)経由なら同一の
# HWCRYPTO_*環境変数がexportされ両方に伝播するため安全。手動実行時の目印として
# 使用した値をマーカーに記録する。
printf 'SHA=%s AES=%s MPI=%s\n' "$HWCRYPTO_SHA" "$HWCRYPTO_AES" "$HWCRYPTO_MPI" > "$OUT/cfg/.hwcrypto_flags.crypto"

INC=$(sed "s#@REPO@#$REPO#g;s#@ESPIDF@#$ESPIDF#g" "$REPO/esp/boot/build_incflags_esp32s3_espidf.txt")
#  cfgディレクトリを先頭に置く(-Iは指定順で検索されるため、"sdkconfig.h"の
#  quote-include解決が本来のesp/config/esp32s3より先に本派生を見つける)。
INC="-I$OUT/cfg $INC"
WPA_INC="-I$WPA/src -I$WPA/src/ap -I$WPA/src/common -I$WPA/src/utils -I$WPA/src/crypto -I$WPA/esp_supplicant/src -I$WPA/port/include"
MB_INC="-I$MB/include -I$MBPORT/include -I$MBPORT/include/mbedtls"
MB_LIB_INC="-I$MB/library"
#  HWSHA用の追加include: esp_sha_internal.h/esp_sha_dma_priv.h(port/sha/core/include)
#  HWAES用の追加include: esp_aes_internal.h(port/aes/include)、esp_aes_dma_priv.h(port/aes/dma/include)
#  HWMPI用の追加include: bignum_impl.h(port/include)は既存MB_INCで解決済み
HWSHA_INC="-I$MBPORT/sha/core/include -I$MBPORT/aes/include -I$MBPORT/aes/dma/include"
WPA_DEF="-D__ets__ -DCONFIG_CRYPTO_MBEDTLS -DCONFIG_ECC -DCONFIG_IEEE80211W -DCONFIG_WPA3_SAE -DEAP_PEER_METHOD -DESP_PLATFORM=1 -DESP_SUPPLICANT -DESPRESSIF_USE -DIEEE8021X_EAPOL -DUSE_WPA2_TASK -DCONFIG_SHA256 -DUSE_WPS_TASK -DTOPPERS_ESP_WIFI_WPA2 -DTOPPERS_ESPIDF_SUPPLY"
#  MBEDTLS_USER_CONFIG_FILE は TLS層(build_mbedtls_tls_espidf_esp32s3_hwcrypto.sh)と
#  必ず同一にする(F-5)。crypto層だけ user_config を欠くと、両層で mbedtls の
#  コンフィグが食い違ったままリンクされる。現に user_config の #undef のうち
#  MBEDTLS_FS_IO / MBEDTLS_PSA_ITS_FILE_C / MBEDTLS_PSA_CRYPTO_STORAGE_C は
#  crypto層(pkparse.c/psa_its_file.c/psa_crypto_storage.c)にも効く＝「SSL/x509層
#  にしか効かない」わけではない。今は構造体レイアウト差を生まない(関数の有無
#  だけ)ため実害は出ていないが、user_config に crypto系マクロを1つ足した瞬間に
#  サイレントABI破壊になる。両層で同じ定義を渡して構造的に塞ぐ。
#  ($MB_DEF/$MB_USER_DEF は展開時に <> や "" を含むため、必ず個別にクォートして渡す)
MB_DEF="-DMBEDTLS_CONFIG_FILE=<mbedtls/esp_config.h>"
MB_USER_DEF='-DMBEDTLS_USER_CONFIG_FILE="mbedtls_user_config.h"'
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
FMP3_INC="$FREERTOS_STUB -I$FMP3/include -I$FMP3_PORT/target/esp32s3_devkitc_gcc -I$FMP3_PORT/arch/xtensa_gcc/esp32s3 -I$FMP3_PORT/arch/xtensa_gcc/common -I$FMP3/arch/gcc -I$FMP3 -I$FMP3/tecs_kernel"
COMPAT="-Dshared_periph_module_t=periph_module_t"
CFLAGS="-c -mlongcalls -ffunction-sections -fdata-sections -Os -w $PREFIX_MAP $FMP3_INC $INC $WPA_INC $MB_INC $HWSHA_INC $WPA_DEF $COMPAT"

: > "$OUT/build_err.log"; fail=0; n=0
compile() { "$CC" $CFLAGS "$MB_DEF" "$MB_USER_DEF" "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }
compile_mb() { "$CC" $MB_LIB_INC $CFLAGS "$MB_DEF" "$MB_USER_DEF" "$1" -o "$OBJ/$2.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: $1"; fail=$((fail+1)); }; n=$((n+1)); }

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

echo "=== wpa_supplicant (S3, \$ESPIDF v5.5.4, hwcrypto SHA:$HWCRYPTO_SHA AES:$HWCRYPTO_AES MPI:$HWCRYPTO_MPI) ==="
for s in $WPA_SRCS; do compile "$WPA/$s" "wpa_$(basename "$s" .c)"; done
"$CC" $CFLAGS $MB_LIB_INC "$MB_DEF" "$MB_USER_DEF" "$WPA/esp_supplicant/src/crypto/tls_mbedtls.c" -o "$OBJ/wpa_tls_mbedtls.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: tls_mbedtls.c"; fail=$((fail+1)); }; n=$((n+1))

echo "=== mbedtls 3.6.x crypto (library/) ==="
for b in $MB_CRYPTO; do compile_mb "$MB/library/$b.c" "mb_$b"; done

echo "=== mbedtls 3.6.x port ==="
for s in $MB_PORT; do compile_mb "$MBPORT/$s" "mbp_$(basename "$s" .c)"; done

#  共有依存(clock/reset・lock・DPORT): SHA/AES/MPIのいずれか有効なら一度だけコンパイル。
#  esp_crypto_lock.c(sha_aes/mpi両lock)・esp_crypto_periph_clk.c(sha/aes/mpiクロック)・
#  dport_access_common.c(S3は自明実装)はesp-idf無改変。実体の割込み禁止/mutexは
#  esp/wifi/hal_src/periph_ctrl.c(periph_rcc_*)・esp/shim/esp_shim_libc.c(_lock_t)既存シム流用。
if [ "$HWCRYPTO_SHA" = 1 ] || [ "$HWCRYPTO_AES" = 1 ] || [ "$HWCRYPTO_MPI" = 1 ]; then
  echo "=== hwcrypto: 共有clock/lock/DPORT (esp-idf esp_security/soc 無改変) ==="
  compile_mb "$SEC/src/esp_crypto_lock.c" "mbp_hwcrypto_crypto_lock"
  compile_mb "$SEC/src/esp_crypto_periph_clk.c" "mbp_hwcrypto_crypto_periph_clk"
  compile_mb "$ESPIDF/components/soc/dport_access_common.c" "mbp_hwcrypto_dport_access_common"
fi

if [ "$HWCRYPTO_SHA" = 1 ]; then
  echo "=== hwcrypto段階1: SHA (esp-idf port sha/core + hal/sha_hal.c 無改変 + 自前DMA代替glue) ==="
  for s in sha/core/esp_sha1.c sha/core/esp_sha256.c sha/core/esp_sha512.c; do
    compile_mb "$MBPORT/$s" "mbp_hwsha_$(basename "$s" .c)"; done
  compile_mb "$HAL/sha_hal.c" "mbp_hwsha_sha_hal"
  compile_mb "$REPO/esp/wifi/hal_src/esp_sha_hwcrypto_glue.c" "mbp_hwcrypto_sha_glue"
fi

if [ "$HWCRYPTO_AES" = 1 ]; then
  echo "=== hwcrypto段階2: AES (非DMA blockモード。esp-idf port aes/block + aes/esp_aes_{common,gcm,xts}.c + hal/aes_hal.c 無改変) ==="
  #  aes/block/esp_aes.c: ECB/CBC/CFB/CTR/OFB(HW block、aes_spinlock=portMUX/割込み禁止で排他)
  #  esp_aes_common.c: init/free/setkey  esp_aes_gcm.c: GCM(CONFIG_MBEDTLS_HARDWARE_GCM無し
  #  =partial-hwパス。GHASH鍵とCTRはHW block AES、GHASH乗算はソフト。DMA/GDMA不使用)
  #  esp_aes_xts.c: XTS(CONFIG_MBEDTLS_CIPHER_MODE_XTS有効のためALTが要求。内部はblock AES)
  compile_mb "$MBPORT/aes/block/esp_aes.c" "mbp_hwaes_esp_aes"
  compile_mb "$MBPORT/aes/esp_aes_common.c" "mbp_hwaes_esp_aes_common"
  compile_mb "$MBPORT/aes/esp_aes_gcm.c" "mbp_hwaes_esp_aes_gcm"
  compile_mb "$MBPORT/aes/esp_aes_xts.c" "mbp_hwaes_esp_aes_xts"
  compile_mb "$HAL/aes_hal.c" "mbp_hwaes_aes_hal"
fi

if [ "$HWCRYPTO_MPI" = 1 ]; then
  echo "=== hwcrypto段階3: MPI/RSA (polling。esp-idf port bignum/{bignum_alt,esp_bignum}.c + hal/mpi_hal.c 無改変) ==="
  #  CONFIG_MBEDTLS_MPI_USE_INTERRUPT無効(cfgで#undef維持)=ISR配線なしのpolling。
  #  bignum_alt.c: esp_mpi_*_hw_op(esp_crypto_mpi_lock_acquire+esp_crypto_mpi_enable_periph_clk)
  #  esp_bignum.c: mbedtls_mpi_exp_mod/mult_mpi(LARGE_KEY_SOFTWARE_MPI=大鍵はソフトfallback)
  compile_mb "$MBPORT/bignum/bignum_alt.c" "mbp_hwmpi_bignum_alt"
  compile_mb "$MBPORT/bignum/esp_bignum.c" "mbp_hwmpi_esp_bignum"
  #  mpi_hal.h は <stdint.h> のみで <stddef.h> を含めず size_t が未定義になる
  #  (本スタブ環境では sys/param.h が stddef を波及させない)。-include stddef.h で補う。
  "$CC" -include stddef.h $MB_LIB_INC $CFLAGS "$MB_DEF" "$MB_USER_DEF" "$HAL/mpi_hal.c" -o "$OBJ/mbp_hwmpi_mpi_hal.o" 2>>"$OUT/build_err.log" || { echo "  FAIL: mpi_hal.c"; fail=$((fail+1)); }; n=$((n+1))
  #  MPI_BLOCK_BASES/MPI_OPERATIONS_REG(RSAメモリブロック/操作レジスタのアドレステーブル)
  #  はesp-idf components/soc/esp32s3/mpi_periph.c(無改変)が定義。SYSTEM等のリンカ
  #  PROVIDEと違い実体データのため.cを追加コンパイルする。
  compile_mb "$ESPIDF/components/soc/esp32s3/mpi_periph.c" "mbp_hwmpi_mpi_periph"
fi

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
