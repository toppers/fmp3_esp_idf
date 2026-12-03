#
#  lwip（IDF 組込み `lwip` コンポーネントの上書き・ヘッダのみ）
#  ============================================================
#  段E（2026-08-15）。移植元の方式は P4 repo `wifi_p4_module/lwip/CMakeLists.txt`
#  （読み取りのみ）。中身は本 repo 用に書き直した（供給元が違うため。理由は下）。
#
#  【機構】ディレクトリ名を意図的に `lwip` にしてある。ESP-IDF のコンポーネント名
#  衝突解決規則（`EXTRA_COMPONENT_DIRS` 由来は組込みコンポーネントより後に登録され、
#  同名なら勝つ）を使い、IDF 組込みの本物 `lwip`（FreeRTOS の sys_arch でビルドされる）を
#  **ソースを持たないコンポーネント**で置き換える。
#
#  【理由】IDF lwip は生 FreeRTOS の sys_arch を使う。FMP3 が
#  `toppers_start()` でコアを握った後は FreeRTOS のタスク（tcpip_thread 等）は
#  実際には走らないので、そのままでは TCP/IP が動かない。よって lwIP は
#  **FMP3 ネイティブの port**（`esp/eth/lwip_port/`）でビルドした自前 liblwip.a を使う。
#  本コンポーネントはヘッダ探索パスだけを供給し、実シンボルは最終リンクで
#  `--whole-archive` の liblwip.a が供給する。
#
#  【本 repo での違い（移植元との差）】lwIP 本体のソースは、P4 repo が使っていた
#  第三のリポジトリ（`~/TOPPERS/asp3_esp_idf/lwip`、素の lwIP 2.2.1）ではなく
#  **submodule `esp-idf`(v5.5.4) の `components/lwip/lwip`** から採る。
#  本 repo は「ESP-IDF only」であり、S3/LX6 側に同じ形の実績がある
#  （`esp/boot/build_lwip_lib_espidf_esp32s3.sh` が同じ場所から liblwip.a を作る）。
#
#  【INCLUDE_DIRS の順序（重要）】`lwip_port/include` を**先**に置く。
#  lwIP が要求する `lwipopts.h` と `arch/cc.h`・`arch/sys_arch.h` は
#  lwip_port/include だけが持つ。IDF 版の `lwipopts.h` が混ざると NO_SYS 等の
#  意味論が変わるので、必ずこちらへ解決させる。
#
#  【compat/posix は公開しない】lwIP の `compat/posix`（`<sys/socket.h>` 等）を
#  出すと lwip を間接参照する他コンポーネントへ漏れて型衝突を招く（移植元の実測）。
#

get_filename_component(_eth_repo "${CMAKE_CURRENT_LIST_DIR}/../../.." REALPATH)
set(_lwip_port_inc "${CMAKE_CURRENT_LIST_DIR}/../lwip_port/include")

if(DEFINED ENV{LWIP} AND NOT "$ENV{LWIP}" STREQUAL "")
    set(_lwip_src "$ENV{LWIP}")
else()
    set(_lwip_src "${_eth_repo}/esp-idf/components/lwip/lwip")
endif()

if(NOT EXISTS "${_lwip_src}/src/include/lwip/init.h")
    message(FATAL_ERROR
        "lwip(override): lwIP のソースが見つからない: ${_lwip_src}/src/include\n"
        "  submodule が populate されていない可能性がある（git submodule update --init --recursive）。\n"
        "  環境変数 LWIP で場所を変えられる。")
endif()

#  SRCS 無し ＝ ヘッダのみ。IDF lwip のオブジェクトは 1 つも作られない。
idf_component_register(
    INCLUDE_DIRS "${_lwip_port_inc}" "${_lwip_src}/src/include"
)
