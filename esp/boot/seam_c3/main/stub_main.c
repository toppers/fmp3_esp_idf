/* seam-C3(ESP32-C3): この stub app は idf.py に「実 bootloader ＋ partition-table を
 * esp32c3 向けにビルドさせる」ためだけに存在する。factory パーティション(0x10000)へ
 * 焼くのは FMP3 の seam イメージ(`cmake -DA1_CHIP=esp32c3 -DA1_C3_SEAM=ON` が生成する
 * build/<dir>/xip/app_xip.bin)であって、この stub ではない。
 * 型は esp/boot/seam_c6/main/stub_main.c と同じ。 */
void app_main(void) {}
