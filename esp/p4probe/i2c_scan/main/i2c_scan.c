/*
 *  ESP32-P4 ボードの I2C を**読み取りのみ**で実測する（段T2・2026-08-15、
 *  未同定 3 件の同定は段T2 の続き・同日追記）
 *  ==========================================================================
 *  判定基準: 非公開作業記録/20260815-tab5-stageT12/AC.md §4・§8
 *  実施記録: 非公開作業記録/20260815-tab5-stageT12/README.md §4・IDENT.md
 *  位置づけ（FMP3 は起動しない・読み口をベンダ純正にする理由）: ../../README.md
 *
 *  ==========================================================================
 *  安全（このファイルの最重要事項）
 *  ==========================================================================
 *  Tab5 の IO エキスパンダ PI4IOE5V6408（0x43 / 0x44）は **LCD リセット・
 *  タッチリセット・C6 電源**などの電源系を握っている
 *  （m5/M5GFX/src/M5GFX.cpp:2539-2568）。**書けば電源が動く。**
 *
 *  ⇒ 本アプリが I2C へ出すのは次の 2 種類だけである:
 *     (1) i2c_master_probe()          … START + アドレス + STOP。データを送らない
 *                                       （esp_driver_i2c/i2c_master.c:1370-1379）
 *     (2) i2c_master_transmit_receive() … レジスタポインタを送って読む
 *                                       （送るのは §読み出し表のポインタのみ）
 *     「書く」API は下の #pragma GCC poison で**コンパイル時に禁止**してある。
 *     うっかり呼ぶと `error: attempt to use poisoned "i2c_master_transmit"` で
 *     ビルドが止まる（＝規律をレビューの善意に頼らない）。
 */
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_chip_info.h"
#include "esp_mac.h"
#include "esp_err.h"
#include "soc/gpio_reg.h"

/*
 *  ここから下で「書く」系 API を使えなくする。
 *  ヘッダの宣言は上で読み終わっているので、宣言そのものは壊さない。
 */
#pragma GCC poison i2c_master_transmit i2c_master_multi_buffer_transmit

#if !defined(P4PROBE_BOARD_TAB5)
#error "P4PROBE_BOARD が未指定（main/CMakeLists.txt を見ること）"
#endif

/*  --------------------------------------------------------------------------
 *  ボード定数（Tab5）。出典は fmp3/target/m5stamp_esp32p4_gcc/tab5_kit.h と同じ。
 *  ここに写しがあるのは、このアプリが FMP3 側のヘッダをリンクしないため
 *  （IDF アプリ単体で完結させる）。**値を直すときは両方直すこと。**
 *  ------------------------------------------------------------------------ */
#define BOARD_NAME        "M5Stack Tab5"
#define I2C_INT_SDA       31     /* 内部バス [一次: M5GFX.cpp:2526-2531] */
#define I2C_INT_SCL       32
#define I2C_EXT_SDA       53     /* 外部 Port A [一次: M5Unified.cpp:115]（negative control 用） */
#define I2C_EXT_SCL       54
#define C6_SDIO_GPIO_LO   8      /* C6 の SDIO は G8-G15 帯 [一次: M5 docs]。個別割当は二次情報 */
#define C6_SDIO_GPIO_HI   15

#define SCAN_LO           0x08   /* I2C の予約領域を避けた標準的な掃引範囲 */
#define SCAN_HI           0x77

/*  期待するデバイス（PLAN §2-3 の想定。**期待値であって真理ではない**）  */
typedef struct { uint8_t addr; const char *name; } known_t;
static const known_t k_known[] = {
    { 0x10, "ES8388? (codec, 候補1)" },
    { 0x11, "ES8388? (codec, 候補2)" },
    { 0x14, "GT911 (touch, INT=high 側アドレス)" },
    { 0x32, "RX8130CE (RTC)" },
    { 0x40, "INA226 (電力) / ES7210 (mic) の候補が重なる" },
    { 0x41, "ES7210? (mic 候補)" },
    { 0x42, "ES7210? (mic 候補)" },
    { 0x43, "PI4IOE5V6408 #1 (IO expander)" },
    { 0x44, "PI4IOE5V6408 #2 (IO expander)" },
    { 0x55, "ST7123/ST7121 (touch, 新世代)" },
    { 0x5D, "GT911 (touch, INT=low 側アドレス)" },
    { 0x68, "BMI270? (IMU 候補)" },
    { 0x69, "BMI270 (IMU)" },
};

/*  --------------------------------------------------------------------------
 *  読み出し表（**この表に無いレジスタは読まない**＝AC §4-4 S-2）
 *  すべて「レジスタポインタを送って読む」形。ポインタ以外のバイトは送らない。
 *  ------------------------------------------------------------------------ */
typedef struct {
    uint8_t     addr;
    uint8_t     reg[2];
    uint8_t     reglen;
    uint8_t     rdlen;
    const char *what;
} ro_read_t;

static const ro_read_t k_reads[] = {
    { 0x43, {0x01}, 1, 1, "PI4IOE #1 reg0x01 Device ID & Control" },
    { 0x43, {0x0F}, 1, 1, "PI4IOE #1 reg0x0F Input Status" },
    { 0x44, {0x01}, 1, 1, "PI4IOE #2 reg0x01 Device ID & Control" },
    { 0x44, {0x0F}, 1, 1, "PI4IOE #2 reg0x0F Input Status" },
    { 0x40, {0xFE}, 1, 2, "0x40 reg0xFE (INA226 なら Manufacturer ID=0x5449)" },
    { 0x40, {0xFF}, 1, 2, "0x40 reg0xFF (INA226 なら Die ID=0x2260)" },
    { 0x40, {0xFD}, 1, 1, "0x40 reg0xFD (ES7210 なら CHIPID1=0x72)" },
    { 0x41, {0xFD}, 1, 1, "0x41 reg0xFD (ES7210 なら CHIPID1=0x72)" },
    { 0x41, {0xFE}, 1, 1, "0x41 reg0xFE (ES7210 なら CHIPID0=0x10)" },
    /*
     *  2 パス目で足した 2 本（2026-08-15）。1 パス目の実測で
     *    0x40 reg0xFE/0xFF = ff ff（＝INA226 ではない）
     *    0x41 reg0xFE      = 54    （＝INA226 の Manufacturer ID 0x5449 の上位バイト）
     *  となり、「INA226 は 0x40」という想定（M5Unified の既定値）が崩れた。
     *  16bit レジスタを 1 バイトしか読んでいなかったので、**同じレジスタを
     *  2 バイトで読み直す**。読む先は増えていない（長さだけを直した）。
     */
    { 0x41, {0xFE}, 1, 2, "0x41 reg0xFE を 2 バイトで（INA226 なら 0x5449）" },
    { 0x41, {0xFF}, 1, 2, "0x41 reg0xFF を 2 バイトで（INA226 なら 0x2260）" },
    { 0x42, {0xFD}, 1, 1, "0x42 reg0xFD" },
    { 0x42, {0xFE}, 1, 1, "0x42 reg0xFE" },
    { 0x10, {0x00}, 1, 1, "0x10 reg0x00 (ES8388 なら Chip Control 1)" },
    { 0x11, {0x00}, 1, 1, "0x11 reg0x00 (ES8388 なら Chip Control 1)" },
    { 0x68, {0x00}, 1, 1, "0x68 reg0x00 (BMI270 なら CHIP_ID=0x24)" },
    { 0x69, {0x00}, 1, 1, "0x69 reg0x00 (BMI270 なら CHIP_ID=0x24)" },
    { 0x55, {0x00, 0x00}, 2, 1, "ST touch FW version (M5GFX.cpp:2591 と同一手順)" },
    { 0x14, {0x81, 0x40}, 2, 4, "GT911 Product ID (期待 \"911\\0\")" },
    { 0x5D, {0x81, 0x40}, 2, 4, "GT911 Product ID (期待 \"911\\0\")" },
    /*
     *  段T2 の続き（2026-08-15・AC §8-2）で追加。0x36 の正体候補（SC202CS/SC2356
     *  カメラセンサ）の ID レジスタ。根拠: espressif/esp-video-components の
     *  esp_cam_sensor/sensors/sc202cs（SC202CS_SCCB_ADDR=0x36・SC202CS_PID=0xeb52・
     *  SC202CS_REG_SENSOR_ID_H/L=0x3107/0x3108）。sc202cs_detect() がストリーミング
     *  設定前に無条件で読む ID レジスタであり、FIFO pop 等のトリガ型ではない
     *  （BMI270 CHIP_ID・INA226 Manufacturer/Die ID と同じ位置づけ）。
     */
    { 0x36, {0x31, 0x07}, 2, 1, "SC202CS/SC2356 候補: PID high (期待 0xEB)" },
    { 0x36, {0x31, 0x08}, 2, 1, "SC202CS/SC2356 候補: PID low (期待 0x52)" },
};

/*
 *  --------------------------------------------------------------------------
 *  未同定アドレス用の「生読み」表（2 パス目で追加・2026-08-15）
 *  --------------------------------------------------------------------------
 *  1 パス目で **想定表に無い 0x28 と 0x36 が ACK した**。正体が分からない相手に
 *  レジスタポインタを送るのは危ない（デバイスによっては 1 バイトの書込みが
 *  「コマンド」になる）。そこで **i2c_master_receive() で 1 バイトも書かずに読む**
 *  ——現在のレジスタポインタの中身が出るだけだが、**書込みリスクはゼロ**である。
 *  得られるのは弱い証拠でしかないので、同定の断定には使わない。
 */
static const uint8_t k_rawread[] = { 0x28, 0x36 };

/*  掃引結果（1=ACK）  */
static uint8_t s_ack_int[128];
static uint8_t s_ack_ext[128];

/*  読み出し結果の保存（パネル世代の判別に使う分だけ）  */
static bool    s_st_fw_ok;
static uint8_t s_st_fw;
static bool    s_gt_id_ok;
static uint8_t s_gt_id[4];

static const char *known_name(uint8_t addr)
{
    for (size_t i = 0; i < sizeof(k_known) / sizeof(k_known[0]); i++) {
        if (k_known[i].addr == addr) { return k_known[i].name; }
    }
    return NULL;
}

/*
 *  1 本のバスを掃引して ACK マップを出す。
 *  戻り値: ACK した個数。ack[] に 0/1 を入れる（NULL 可）。
 */
static int scan_bus(const char *label, int sda, int scl, uint8_t *ack,
                    i2c_master_bus_handle_t *ret_bus)
{
    i2c_master_bus_config_t cfg = {
        .i2c_port          = -1,               /* 自動選択 */
        .sda_io_num        = sda,
        .scl_io_num        = scl,
        .clk_source        = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = { .enable_internal_pullup = true },
    };
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = i2c_new_master_bus(&cfg, &bus);
    printf("\n[i2c] ==== %s: SDA=G%d SCL=G%d  i2c_new_master_bus -> %s ====\n",
           label, sda, scl, esp_err_to_name(err));
    if (err != ESP_OK) { return -1; }

    printf("[i2c] %s ACK マップ（行=上位4bit・列=下位4bit・'--'=NACK）\n", label);
    printf("      0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f\n");
    int n = 0;
    for (int hi = 0; hi < 8; hi++) {
        printf("  %d0:", hi);
        for (int lo = 0; lo < 16; lo++) {
            int a = hi * 16 + lo;
            if (a < SCAN_LO || a > SCAN_HI) { printf("   "); continue; }
            /*  probe は START+アドレス+STOP のみ。データを送らない。  */
            esp_err_t r = i2c_master_probe(bus, (uint16_t) a, 50);
            if (r == ESP_OK) {
                if (ack) { ack[a] = 1; }
                n++;
                printf(" %02x", a);
            } else {
                printf(" --");
            }
        }
        printf("\n");
    }
    printf("[i2c] %s: ACK %d 個 / 走査 %d 個（0x%02x-0x%02x）\n",
           label, n, SCAN_HI - SCAN_LO + 1, SCAN_LO, SCAN_HI);
    for (int a = 0; a < 128; a++) {
        if (ack && ack[a]) {
            const char *nm = known_name((uint8_t) a);
            printf("[i2c] %s ACK 0x%02x  %s\n", label, a, nm ? nm : "（想定表に無い）");
        }
    }
    if (ret_bus) { *ret_bus = bus; } else { i2c_del_master_bus(bus); }
    return n;
}

/*  読み出し表を実行する（ACK した相手にだけ）  */
static void do_reads(i2c_master_bus_handle_t bus)
{
    printf("\n[i2c] ==== ID / 入力レジスタの読み（表に列挙したものだけ）====\n");
    for (size_t i = 0; i < sizeof(k_reads) / sizeof(k_reads[0]); i++) {
        const ro_read_t *e = &k_reads[i];
        if (!s_ack_int[e->addr]) { continue; }

        i2c_device_config_t dcfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address  = e->addr,
            .scl_speed_hz    = 100000,
        };
        i2c_master_dev_handle_t dev = NULL;
        if (i2c_master_bus_add_device(bus, &dcfg, &dev) != ESP_OK) {
            printf("[i2c] 0x%02x: add_device 失敗\n", e->addr);
            continue;
        }
        uint8_t buf[8] = {0};
        esp_err_t r = i2c_master_transmit_receive(dev, e->reg, e->reglen,
                                                  buf, e->rdlen, 200);
        if (r == ESP_OK) {
            printf("[i2c] 0x%02x <-", e->addr);
            for (int k = 0; k < e->rdlen; k++) { printf(" %02x", buf[k]); }
            printf("   %s\n", e->what);
            if (e->addr == 0x55 && e->reglen == 2) { s_st_fw_ok = true; s_st_fw = buf[0]; }
            if ((e->addr == 0x14 || e->addr == 0x5D) && e->reglen == 2) {
                s_gt_id_ok = true; memcpy(s_gt_id, buf, 4);
            }
        } else {
            printf("[i2c] 0x%02x <- 読めず（%s）   %s\n",
                   e->addr, esp_err_to_name(r), e->what);
        }
        i2c_master_bus_rm_device(dev);
    }
}

/*  未同定アドレスの生読み（レジスタポインタを送らない＝1 バイトも書かない）  */
static void do_rawreads(i2c_master_bus_handle_t bus)
{
    printf("\n[i2c] ==== 未同定アドレスの生読み（1 バイトも書かない）====\n");
    for (size_t i = 0; i < sizeof(k_rawread) / sizeof(k_rawread[0]); i++) {
        uint8_t addr = k_rawread[i];
        if (!s_ack_int[addr]) { continue; }
        i2c_device_config_t dcfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address  = addr,
            .scl_speed_hz    = 100000,
        };
        i2c_master_dev_handle_t dev = NULL;
        if (i2c_master_bus_add_device(bus, &dcfg, &dev) != ESP_OK) { continue; }
        uint8_t buf[2] = {0};
        esp_err_t r = i2c_master_receive(dev, buf, sizeof(buf), 200);
        if (r == ESP_OK) {
            printf("[i2c] 0x%02x <- %02x %02x   （現在のレジスタポインタの中身。"
                   "同定の根拠にはならない）\n", addr, buf[0], buf[1]);
        } else {
            printf("[i2c] 0x%02x <- 読めず（%s）\n", addr, esp_err_to_name(r));
        }
        i2c_master_bus_rm_device(dev);
    }
}

/*
 *  パネル世代の判別。**判別式は AC §4-5 で実測前に固定したもの**であり、
 *  実測を見てから式を変えない。当たらなければ「保留」と言う（推定で断定しない）。
 */
static void verdict_panel(void)
{
    bool gt = (s_ack_int[0x14] || s_ack_int[0x5D]);
    bool st =  s_ack_int[0x55];
    bool gt_id_911 = s_gt_id_ok && s_gt_id[0] == '9' && s_gt_id[1] == '1' && s_gt_id[2] == '1';

    printf("\n[i2c] ==== パネル世代の判別（判別式は AC §4-5 で事前固定）====\n");
    printf("[i2c]   touch GT911 側 ACK(0x14/0x5D) = %d / ST712x 側 ACK(0x55) = %d\n", gt, st);
    if (s_gt_id_ok) {
        printf("[i2c]   GT911 Product ID = %02x %02x %02x %02x\n",
               s_gt_id[0], s_gt_id[1], s_gt_id[2], s_gt_id[3]);
    }
    if (s_st_fw_ok) { printf("[i2c]   ST touch FW version = %02x\n", s_st_fw); }

    if (gt && st) {
        printf("PANEL_GEN: HOLD(矛盾: 旧世代と新世代のタッチが両方 ACK した)\n");
    } else if (gt && gt_id_911) {
        printf("PANEL_GEN: OLD(ILI9881C + GT911)\n");
    } else if (st && s_st_fw_ok && s_st_fw == 3) {
        printf("PANEL_GEN: NEW_ST7123\n");
    } else if (st && s_st_fw_ok && s_st_fw == 1) {
        printf("PANEL_GEN: NEW_ST7121\n");
    } else {
        printf("PANEL_GEN: HOLD(判別式に当たらない。**不在と断定しない**"
               "——タッチのリセットは IO エキスパンダ配下で、本アプリは拡張器へ書かない)\n");
    }
}

/*
 *  参考データ: GPIO 入力レジスタの**生読み**（設定を一切変えない）。
 *  C6 は SDIO2 の 6 線で G8-G15 帯に繋がるとされるが、**これは配線の証明ではない**。
 *  読んでいるのは「今この瞬間の入力段の値」だけで、入力段が有効かどうかも見ていない。
 */
static void dump_gpio_in(void)
{
    uint32_t in0 = *(volatile uint32_t *) GPIO_IN_REG;
    uint32_t in1 = *(volatile uint32_t *) GPIO_IN1_REG;
    printf("\n[gpio] ==== GPIO 入力レジスタの生読み（参考・書込みなし）====\n");
    printf("[gpio] GPIO_IN_REG(0-31)  = 0x%08" PRIx32 "\n", in0);
    printf("[gpio] GPIO_IN1_REG(32-63)= 0x%08" PRIx32 "\n", in1);
    printf("[gpio] C6/SDIO 帯とされる G%d-G%d:", C6_SDIO_GPIO_LO, C6_SDIO_GPIO_HI);
    for (int g = C6_SDIO_GPIO_LO; g <= C6_SDIO_GPIO_HI; g++) {
        printf(" G%d=%d", g, (int) ((in0 >> g) & 1));
    }
    printf("\n[gpio] **これは配線の証明にならない**（C6 は給電されていない可能性が高い。"
           "給電は拡張器への書込みを要するので本段では行わない）\n");
}

void app_main(void)
{
    uint8_t mac[6] = {0};
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    (void) esp_read_mac(mac, ESP_MAC_BASE);

    printf("\n\n==== p4probe/i2c_scan: %s ====\n", BOARD_NAME);
    printf("[id] base MAC = %02x:%02x:%02x:%02x:%02x:%02x\n",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    printf("[id] chip revision = v%d.%d / cores = %d\n",
           ci.revision / 100, ci.revision % 100, ci.cores);
    printf("[id] **読み取りのみ**（I2C へデータを書く API はコンパイル時に禁止してある）\n");

    /*  内部バス: 本命  */
    i2c_master_bus_handle_t bus = NULL;
    int n_int = scan_bus("internal", I2C_INT_SDA, I2C_INT_SCL, s_ack_int, &bus);
    if (n_int >= 0) {
        do_reads(bus);
        do_rawreads(bus);
        verdict_panel();
        i2c_del_master_bus(bus);
    }

    /*  外部バス（Port A・何も挿していない）: negative control  */
    int n_ext = scan_bus("external(NC)", I2C_EXT_SDA, I2C_EXT_SCL, s_ack_ext, NULL);

    dump_gpio_in();

    printf("\n[i2c] ==== まとめ ====\n");
    printf("[i2c] internal ACK=%d / external(negative control) ACK=%d\n", n_int, n_ext);
    printf("[i2c] NC 判定: %s（外部バスに ACK が出たら『常に ACK を返す掃引』を疑う）\n",
           (n_ext == 0) ? "OK(0 件)" : "NG(0 件ではない)");
    printf("i2c_scan: done. [TTSP_RESULT: DONE]\n");

    for (;;) { vTaskDelay(pdMS_TO_TICKS(1000)); }
}
