/*
 *  build_fmp3_lib.sh 内部リンク用の弱シンボルスタブ（fmp_eth_probe 版）
 *
 *  wifi_p4_module/apps/fmp_wifi_scan_probe/idf_link_stubs.c を雛形に、esp_eth
 *  版として作成（出典: 同ファイル）。
 *
 *  build_fmp3_lib.sh の内部 make は configure.rb/cfg.rb --pass 3 の「設定検証」
 *  のために FMP3 単体で一時 ELF(`fmp`) をフルリンクする（-lkernel -lc -lgcc の
 *  みで、esp_eth（libeth.a）は含まれない）。本アプリ fmp_eth_probe.c は
 *  esp_eth_driver_install() 等（libeth.a・IDF 側 idf.py 最終リンクでのみ解決可能）
 *  を呼ぶため、この内部リンクだけでは未解決シンボルになる。ここで
 *  __attribute__((weak)) の空スタブを提供して内部リンクを通す。
 *
 *  【重要・weak が strong を遮蔽し得る】GNU ld はアーカイブ走査時、未解決
 *  シンボルを weak 定義でも解決してメンバを取り込む。本スタブは libfmp3.a に
 *  同梱され、参照元（fmp_eth_probe.o）も同アーカイブ内にあるため、最終リンクで
 *  後続の libeth.a から strong 実装が取り込まれない可能性がある。よって
 *  build_eth_probe.sh は libeth.a を -Wl,--whole-archive で強制取り込みして
 *  strong 実装を必ずリンクへ入れ（weak+strong は strong 勝ち・多重定義に
 *  ならない）、さらに .map を機械検証してスタブが最終 ELF に採用されて
 *  いないことを確認する（wifi 版と同じ思想）。
 *
 *  スタブが万一採用された場合に「ログにも出ず挙動だけ狂う」ことを避けるため、
 *  全スタブは失敗値（ESP_FAIL / NULL）を返す。
 */
#include <stddef.h>

typedef int esp_err_t;
#define ESP_FAIL   -1

/*  esp_eth のエントリ（fmp_eth_probe.c が直接参照する 3 シンボル）。
 *  引数型は不透明ポインタ/整数で受ける（内部リンクを通すだけの目的なので
 *  ABI 一致は不要。実体は最終リンクで libeth.a の strong 実装が使われる）。 */
__attribute__((weak)) void *esp_eth_mac_new_esp32(const void *esp32_config,
		const void *config) { (void) esp32_config; (void) config; return NULL; }
__attribute__((weak)) void *esp_eth_phy_new_ip101(const void *config) {
		(void) config; return NULL; }
__attribute__((weak)) esp_err_t esp_eth_driver_install(const void *config,
		void **out_hdl) { (void) config; (void) out_hdl; return ESP_FAIL; }
__attribute__((weak)) esp_err_t esp_eth_start(void *hdl) { (void) hdl; return ESP_FAIL; }

/*
 *  【フェーズ2 追加】netif_esp_eth.o（lwIP netif グルー、libfmp3.a 内）が参照
 *  する esp_eth データ経路 API の weak スタブ。pass-3 検証リンク（libeth.a 不在）
 *  を通すためだけのもの。最終リンクでは libeth.a の strong 実装が勝つ
 *  （esp_eth_driver_install 等と同じ理由）。
 */
__attribute__((weak)) esp_err_t esp_eth_transmit(void *hdl, void *buf, size_t length) {
	(void) hdl; (void) buf; (void) length; return ESP_FAIL;
}
__attribute__((weak)) esp_err_t esp_eth_update_input_path(void *hdl, void *stack_input,
		void *priv) { (void) hdl; (void) stack_input; (void) priv; return ESP_FAIL; }
__attribute__((weak)) esp_err_t esp_eth_ioctl(void *hdl, int cmd, void *data) {
	(void) hdl; (void) cmd; (void) data; return ESP_FAIL;
}

/*
 *  【フェーズ2 追加】netif_esp_eth.o が参照する lwIP API の weak スタブ
 *  （出典: wifi_p4_module/apps/fmp_wifi_sta/idf_link_stubs.c の同種ブロック）。
 *  pass-3 検証リンク（liblwip.a 不在）を通すためだけのもの。最終リンクでは
 *  liblwip.a の strong 実装が勝つ（strong>weak、順序無関係）。
 *  ip4_addr_get_u32/netif_ip4_addr/netif_ip4_gw/ip4_addr_isany_val は lwIP
 *  ヘッダの static inline/マクロのため実体シンボルが無く、スタブ不要
 *  （wifi 版 netif_esp_hosted.c と同じ理由でここに現れない）。
 */
__attribute__((weak)) void *pbuf_alloc(int layer, int length, int type) { (void) layer; (void) length; (void) type; return NULL; }
__attribute__((weak)) int pbuf_take(void *buf, const void *dataptr, int len) { (void) buf; (void) dataptr; (void) len; return ESP_FAIL; }
__attribute__((weak)) int pbuf_free(void *p) { (void) p; return 0; }
__attribute__((weak)) int tcpip_input(void *p, void *inp) { (void) p; (void) inp; return ESP_FAIL; }
__attribute__((weak)) int tcpip_init(void (*initfunc)(void *), void *arg) { (void) initfunc; (void) arg; return 0; }
__attribute__((weak)) int tcpip_callback(void (*function)(void *), void *ctx) { (void) function; (void) ctx; return ESP_FAIL; }
__attribute__((weak)) void *netif_add(void *netif, const void *ipaddr, const void *netmask, const void *gw, void *state, void *init, void *input) { (void) netif; (void) ipaddr; (void) netmask; (void) gw; (void) state; (void) init; (void) input; return NULL; }
__attribute__((weak)) void netif_set_default(void *netif) { (void) netif; }
__attribute__((weak)) void netif_set_status_callback(void *netif, void *cb) { (void) netif; (void) cb; }
__attribute__((weak)) void netif_set_link_up(void *netif) { (void) netif; }
__attribute__((weak)) void netif_set_up(void *netif) { (void) netif; }
__attribute__((weak)) void netif_set_down(void *netif) { (void) netif; }
__attribute__((weak)) void netif_set_link_down(void *netif) { (void) netif; }
__attribute__((weak)) int dhcp_start(void *netif) { (void) netif; return ESP_FAIL; }
__attribute__((weak)) void dhcp_release_and_stop(void *netif) { (void) netif; }
__attribute__((weak)) int etharp_output(void *netif, void *q, const void *ipaddr) { (void) netif; (void) q; (void) ipaddr; return ESP_FAIL; }
__attribute__((weak)) char *ip4addr_ntoa_r(const void *addr, char *buf, int buflen) { (void) addr; if (buf && buflen > 0) buf[0] = 0; return buf; }

/*
 *  --- 分類A（--wrap 対象）の real シンボル用 weak スタブ ---
 *
 *  eth_os_fmp3.c の __wrap_* は「g_fmp3_active 未設定なら __real_* へ委譲」する
 *  設計（mapping.md §3）のため、__real_xTaskCreatePinnedToCore 等を参照する。
 *  build_eth_probe.sh は FMP3 側 pass3 内部リンクにも $WRAP_FLAGS（-Wl,--wrap=…）
 *  を渡すので、GNU ld の規則により「__real_X への未定義参照は X へ解決」される。
 *  その X（real FreeRTOS/esp_hw_support 実体）は pass3 内部リンクには存在しない
 *  ため、ここで real 名の weak スタブとして定義して内部リンクを通す。
 *
 *  【最終リンクでの扱い】IDF 最終リンクでは同名の strong 実体（libfreertos.a /
 *  libesp_hw_support.a、IDF 起動が実際に使うため必ずリンク済み）が存在するので、
 *  これら weak スタブは strong に上書きされ、idf_link_stubs.o 自体も最終 ELF に
 *  取り込まれない（build_eth_probe.sh の .map 検証で確認）。__real_X は --wrap に
 *  より real の strong 実体へ解決されるため、委譲は正しく real へ向かう。
 *
 *  ※ 意図的に real 名（"__real_" を付けない）で定義する。"__real_X" という名で
 *    定義すると、その参照が「未定義でなくなる」ため --wrap の __real_→real
 *    リダイレクトが効かなくなり、最終リンクでも real でなく本スタブが使われて
 *    しまう（委譲先が壊れる）。
 *
 *  シグネチャは可変引数で受ける（リンク解決のみが目的で、C は名前マングルせず
 *  引数の機械表現に依存しないため実体は呼ばれない。pass3 ELF は実行しない）。
 */
__attribute__((weak)) int  xTaskCreatePinnedToCore(void) { return 0; }
__attribute__((weak)) void vTaskDelay(void) {}
__attribute__((weak)) void vTaskDelete(void) {}
__attribute__((weak)) void vTaskGenericNotifyGiveFromISR(void) {}
__attribute__((weak)) unsigned int ulTaskGenericNotifyTake(void) { return 0; }
__attribute__((weak)) void *xQueueCreateMutex(void) { return NULL; }
__attribute__((weak)) int  xQueueSemaphoreTake(void) { return 0; }
__attribute__((weak)) int  xQueueGenericSend(void) { return 0; }
__attribute__((weak)) void vQueueDelete(void) {}
__attribute__((weak)) esp_err_t esp_intr_alloc(void) { return ESP_FAIL; }
__attribute__((weak)) esp_err_t esp_intr_enable(void) { return ESP_FAIL; }
__attribute__((weak)) esp_err_t esp_intr_free(void) { return ESP_FAIL; }

/*  esp_event_loop_create_default: probe が esp_eth_start 前に呼ぶ（真因修正）。
 *  最終リンクでは上書き esp_event(esp_event_override.c) の strong 実装が勝つ。 */
__attribute__((weak)) esp_err_t esp_event_loop_create_default(void) { return ESP_FAIL; }

/*  【フェーズ2 追加・実 EMAC 割込み配線】esp_intr_reserve: eth_os_fmp3.c の
 *  __wrap_esp_intr_alloc が EMAC 割込みマトリクス配線時に呼ぶ（fmp3_sdmmc.c の
 *  前例と同じ IDF 動的割込みアロケータ競合防止）。real 実装は esp_hw_support
 *  （EXCLUDE_COMPONENTS に含めず既定でビルド対象。intr_alloc.c.obj）にあり
 *  pass3 内部リンクには存在しないため、他の real 名 weak スタブと同じ理由で
 *  ここに置く。最終リンクでは real strong 実装が勝つ。 */
__attribute__((weak)) esp_err_t esp_intr_reserve(int intno, int cpu) {
	(void) intno; (void) cpu; return ESP_FAIL;
}

/*
 *  esp_timer_get_time は --wrap 対象外（別オブジェクト esp_timer_impl_systimer.c.obj
 *  の real 実装。レジスタ直読み）。eth_os_fmp3.c の esp_timer 周期実装が満了判定に
 *  直接参照するため、pass3 内部リンク（real esp_timer 不在）を通すための weak
 *  スタブを置く。最終リンクでは real strong 実装が勝つ（他の real 名 weak スタブと
 *  同じ扱い。idf_link_stubs.o は最終 ELF に不採用）。 */
__attribute__((weak)) long long esp_timer_get_time(void) { return 0; }

/*  【esp_timer_create 等のスタブは意図的に置かない】esp_timer_* も --wrap 対象だが、
 *  eth_os_fmp3.c の __wrap_esp_timer_* は __real_ へ委譲しない純 stub のため、
 *  __real_esp_timer_* への参照が発生しない（＝pass3 内部リンクでも未定義に
 *  ならない）。ここに real 名 weak スタブを置くと、逆に最終リンクで --wrap 下の
 *  __real_ 参照経路を横取りして idf_link_stubs.o が最終 ELF に採用されてしまう
 *  （実測で確認。eth_os_fmp3.c の esp_timer 節コメント参照）。よって置かない。 */
