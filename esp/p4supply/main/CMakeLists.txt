#  esp_lcd（DSI）と esp_psram を「使う」ことで、両コンポーネントが確実に
#  ビルド対象へ入るようにする。main 自体の中身に意味は無い。
idf_component_register(SRCS "supply_main.c"
                       REQUIRES esp_lcd esp_psram esp_driver_gpio)
