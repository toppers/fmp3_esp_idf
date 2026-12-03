#  ESP32-P4 供給ビルド（段v-2・2026-08-16）
#  =========================================================================
#  **アプリではない。** ここで作った .bin は 1 度も焼かない。
#  目的はただ 1 つ——PSRAM(hex 32MB/200MHz) と MIPI-DSI が**有効な設定**で
#  ESP-IDF を 1 度建て、その `build.ninja` から
#    (1) 各 .c の**実際のコンパイル命令**（`ninja -t commands`）
#    (2) `-I` の一覧（`esp/eth/idf_incflags_esp32p4.sh` と同じ機構）
#  を採ることである。フラグを手で書き写さないため（段E の
#  `esp/eth/build_eth_lib_espidf_esp32p4.sh` 冒頭の設計をそのまま採る）。
#
#  なぜ既存のビルドを使えないか（事実）:
#    - `fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_loader`（方式(a) の殻）は
#      `# CONFIG_SPIRAM is not set` なので **esp_psram の obj が 1 本も無い**。
#    - `esp/boot/seam_p4` は bootloader/partition-table を作るためのもので、
#      **その sdkconfig を変えると実機へ焼く bootloader が変わる**（触らない）。
#
#  使い方:
#    export IDF_PATH=$PWD/esp-idf IDF_TOOLS_PATH=$HOME/tools/espressif
#    . $IDF_PATH/export.sh
#    cd esp/p4supply && idf.py build
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(p4supply)
