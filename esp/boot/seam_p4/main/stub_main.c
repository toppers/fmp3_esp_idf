/* seam-P4(ESP32-P4): この stub app は idf.py に「実 bootloader ＋ partition-table を
 * esp32p4 向けにビルドさせる」ためだけに存在する。factory パーティション(0x10000)へ
 * 焼くのは FMP3 の seam イメージ(build/seam-p4-smp/xip/app_xip.bin)であって
 * この stub ではない。型は esp/boot/seam_s3_lx7/main/stub_main.c と同じ。 */
void app_main(void) {}
