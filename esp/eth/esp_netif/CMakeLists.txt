#
#  esp_netif（IDF 組込み `esp_netif` コンポーネントの上書き・ヘッダのみ）
#  ====================================================================
#  段E（2026-08-15）。方式の移植元は P4 repo `wifi_p4_module/esp_netif/CMakeLists.txt`。
#
#  【理由】本構成は esp_netif を**一切使わない**（TCP/IP は `esp/eth/net/netif_esp_eth.c` が
#  生 lwIP の `netif_add` で直に立てる。本 repo の S3 側 `esp/wifi/net/netif_esp32s3.c` と同じ型）。
#  本物のまま残すと `esp_netif_lwip.c` が IDF lwip を参照し、上書きした lwip（ヘッダのみ）と
#  噛み合わず、あるいは IDF lwip が引き込まれて自前 liblwip.a と多重定義になる。
#  ⇒ **ソースを持たないコンポーネント**にして、オブジェクトを 1 つも作らせない。
#
#  【ヘッダは submodule の実物をそのまま指す（移植元との差）】
#  P4 repo は IDF のヘッダ 12 本（2,540 行）を自リポジトリへ複製していたが、
#  本 repo は `esp-idf` submodule を持っているので**複製しない**。
#  複製は「IDF を上げたときに古いヘッダが黙って残る」経路を作るだけである。
#
#  【将来 undefined esp_netif_* が出たら】スタブを足すのではなく、
#  「本当に esp_netif を呼んでいる箇所」を探して潰すこと（移植元の注記どおり）。
#

get_filename_component(_eth_repo "${CMAKE_CURRENT_LIST_DIR}/../../.." REALPATH)
set(_netif_inc "${_eth_repo}/esp-idf/components/esp_netif/include")

if(NOT EXISTS "${_netif_inc}/esp_netif.h")
    message(FATAL_ERROR "esp_netif(override): IDF のヘッダが見つからない: ${_netif_inc}")
endif()

idf_component_register(
    INCLUDE_DIRS "${_netif_inc}"
    REQUIRES esp_common esp_event lwip
)
