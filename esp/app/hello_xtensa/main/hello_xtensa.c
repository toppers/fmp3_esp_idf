/*
 *  ESP32-S3 FMP3 移植プロジェクト / Step1: 標準ESP-IDFアプリでの起動確認
 *
 *  ESP-IDF の app_main から起動し、チップ情報と Xtensa サイクルカウンタ
 *  (CCOUNT) を読み出して、トゥールチェーン・QEMU・UART経路の疎通を
 *  確認する最小プログラム。ブート（クロック初期化・キャッシュ設定・
 *  ベクタテーブル）は ESP-IDF に委譲する（esp32_p4 の step1/hello_p4
 *  と同じ方針。詳細は 非公開作業記録/20260706-initial-implementation/design.md）。
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_chip_info.h"
#include "esp_timer.h"
#include "xtensa/hal.h"

void app_main(void)
{
    esp_chip_info_t info;
    esp_chip_info(&info);

    printf("\n==== ESP32-S3 FMP3 port / Step1 hello ====\n");
    printf("chip cores = %d, revision = %d.%d\n",
           info.cores, info.revision / 100, info.revision % 100);

    /* CCOUNT と esp_timer（マイクロ秒）を 1 秒間隔で観測し、CCOUNTの周波数を実測する */
    unsigned  last_cyc  = xthal_get_ccount();
    int64_t   last_time = esp_timer_get_time();
    for (int i = 0; ; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        unsigned  now_cyc  = xthal_get_ccount();
        int64_t   now_time = esp_timer_get_time();
        unsigned  d_cyc     = now_cyc - last_cyc;
        int64_t   d_time_us = now_time - last_time;
        printf("[%4d] ccount d=%-10u  time d=%-8lld us  => ccount ~ %lld Hz (%lld MHz)\n",
               i, d_cyc, (long long)d_time_us,
               (long long)((int64_t)d_cyc * 1000000LL / d_time_us),
               (long long)((int64_t)d_cyc * 1000000LL / d_time_us / 1000000LL));
        last_cyc  = now_cyc;
        last_time = now_time;
    }
}
