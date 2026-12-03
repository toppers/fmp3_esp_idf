/* seam-C6(ESP32-C6): この stub app は idf.py に「実 bootloader ＋ partition-table を
 * esp32c6 向けにビルドさせる」ためだけに存在する。factory パーティション(0x10000)へ
 * 焼くのは FMP3 の seam イメージ(`cmake -DA1_CHIP=esp32c6 -DA1_C6_SEAM=ON` が生成する
 * build/<dir>/xip/app_xip.bin、段2 Task 3 で構築済み)であって、この stub ではない。
 * 型は esp/boot/seam_p4/main/stub_main.c と同じ。 */
void app_main(void) {}
