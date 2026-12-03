/*
 *  ============================================================================
 *  PSRAM（8MB quad）の初期化と検査 — `A1_M5_PSRAM=ON` のときだけ入る
 *  ============================================================================
 *  2026-07-26。設計と根拠は `非公開作業記録/20260726-cores3-psram/INVESTIGATION.md`。
 *
 *  【危険な理由を先に書く】PSRAM の仮想窓 `0x3C000000-0x3E000000` の**中に**
 *  我々の DROM(`0x3C100000`) がある。S3 では flash の rodata と PSRAM が
 *  **同じ DBUS 番地空間**を MMU エントリ単位で分け合う。
 *  ⇒ **マッピングを誤ると rodata が壊れて即死する。**
 *  これを避けるため、リンカで `_rodata_reserved_*` / `_instruction_reserved_*` を
 *  定義してある（`esp32s3_xip*.ld`）。IDF の `esp_mmu_map` はそこを空きから除外する。
 *
 *  【判定を先に決めてある】
 *  `psraminit` … サイズが読めるか。**ヒープには繋がない**（まず存在確認だけ）。
 *  `psramrw`   … **範囲全体に「番地に依存した値」を書いて読み返す**。
 *    単に「書けて読めた」では**折り返し（aliasing）を見逃す**——
 *    本セッションで何度も踏んだ「それらしい成功」の型である。
 */
#if defined(M5_PSRAM)

#include <kernel.h>
#include <t_syslog.h>
#include <sil.h>
#include <stdint.h>
#include <stddef.h>

extern void	m5_log_now(const char *msg);
extern void	m5_log_now_u32(const char *msg, unsigned int v);

/*  IDF 側（libpsram.a）。ヘッダを引くと sdkconfig 依存が増えるので最小限で宣言する。 */
extern int		esp_psram_init(void);
extern size_t	esp_psram_get_size(void);
extern int		esp_psram_is_initialized(void);

/*
 *  `esp_psram_extram_test()` を使う。**「純正だから正しい」ではなく、
 *  実装を読んで採用した**（`esp_psram.c: s_test_psram`）:
 *
 *      for (p …) spiram[p] = p ^ 0xAAAAAAAA;              ← **番地に依存した値**
 *      for (p …) if (spiram[p] != (p ^ 0xAAAAAAAA)) errct++;
 *
 *  ⇒ **番地が折り返していれば別の p の値が読めるので必ず落ちる**。
 *  つまり私が欲しかった `FAIL_ALIASED` を、**マップ範囲の全体**で見てくれる。
 *  自前の数点試験より広く、かつ**なぜ検出できるかを説明できる**のでこちらを採る。
 */
extern int		esp_psram_extram_test(void);

/*  ROM の printf（UART0 直・カーネル非依存）。カーネル起動前の唯一の出力手段。 */
extern void		esp_rom_printf(const char *fmt, ...);

/*
 *  これを呼ばないと **rodata が壊れる**（2026-07-26・リンク検査で発見）。
 *
 *  `esp_mmu_map_init()` は IDF の MMU 帳簿を初期化し、その中で
 *  `_instruction_reserved_*` / `_rodata_reserved_*` を読んで
 *  **我々の flash マッピングを「使用済み」として登録する**。
 *  IDF 本体ではこれを `esp_system/port/cpu_start.c:602` が呼んでいるが、
 *  **seam boot は cpu_start をリンクしない**ので**誰も呼ばない**。
 *
 *  見つけ方: リンク後に `nm` で主要シンボルを数えたら
 *  `esp_mmu_map_init` だけ **`--gc-sections` で落ちていた**（＝誰も参照していない）。
 *  ⇒ **「リンクが通った」を「動く」と読まなかったので気づけた。**
 *  呼ばないまま実機で `esp_psram_init()` を叩いていたら、未初期化の帳簿から
 *  空き番地を貰って **DROM を上書き**していた可能性が高い。
 */
extern void		esp_mmu_map_init(void);

/*
 *  ============================================================================
 *  カーネル起動前の初期化（2026-07-28）— **タスク文脈からここへ移した**
 *  ============================================================================
 *
 *  【なぜ移したか】タスク文脈では**二つの要求が同時に満たせない**ことが
 *  実機 p71〜p74 で確定した（`INVESTIGATION.md` §Z）:
 *    ・割込みを**止めなければならない**（init 中に MSPI クロックが変わる。その最中に
 *      flash 上の ISR＝カーネル tick が走ると落ちる。p71〜p73）
 *    ・割込みを**動かさなければならない**（`loc_cpu()` で全部止めると init が完走しない。p74）
 *  ⇒ IDF と同じく「**カーネルが割込みを有効にする前**」に呼ぶのが正道である。
 *
 *  【なぜ `flash_xip_map()` の直後ではないのか — 実測で否定した】
 *  先行記録は候補 1 として「`esp/boot/flash_cache_init.c` の `flash_xip_map()` 直後」を
 *  推していた。**そこでは成立しない**。`start.S` の順序が
 *
 *      _start → flash_xip_map() → hardware_init_hook() → BSSゼロクリア
 *            → (DATA copy: S3 は OMIT_DATA_INIT で省略) → software_init_hook() → sta_ker
 *
 *  であり、**BSS のゼロクリアが flash_xip_map() より後に走る**（S3 は `OMIT_BSS_INIT` を
 *  定義していない＝ループは実行される。`fmp3/arch/xtensa_gcc/esp32s3/chip.cmake` は
 *  `OMIT_DATA_INIT` だけを定義する）。libpsram の状態はすべて .bss にある（実測）:
 *
 *      __bss_start = 0x3fc984c0 .. __bss_end = 0x3fccf558
 *      s_mmu_ctx   = 0x3fcc9364   （IDF の MMU 帳簿。予約領域の登録先）
 *      s_psram_ctx = 0x3fcc9394   （is_chip_initialised / is_initialised / mapped_regions）
 *      s_psram_size= 0x3fcc93c8
 *
 *  ⇒ 候補 1 で初期化すると、**直後の BSS クリアが帳簿を全部消す**。
 *  ハードウェア（MSPI・MMU エントリ・cache bus）だけが設定済みで、IDF 側の帳簿は
 *  「未初期化」に戻る＝**次に誰かが esp_mmu_map を呼べば、使用中の vaddr を
 *  空きとして配る**（＝予約シンボルを足して防いだはずの rodata 破壊が復活する）。
 *  これは「動かないかもしれない」ではなく、**確実に帳簿が消える**という構造の話である。
 *
 *  【選んだ位置】`software_init_hook()`（`fmp3/target/esp32s3_devkitc_gcc/
 *  target_kernel_impl.c`）の `chip_rom_libc_init()` の後・`target_mprc_initialize()` の前。
 *  この地点が満たすもの（すべて start.S / target_kernel_impl.c を読んで確認した事実）:
 *    1. BSS クリア済み・DATA 有効（.data はブートローダがロード済み＝OMIT_DATA_INIT）
 *    2. 割込みは全禁止（`_start` の `rsil a2,15` 以降、sta_ker まで誰も戻さない）
 *       ⇒ **flash 上の ISR を踏む余地が無い**（p71〜p73 の死因が消える）
 *    3. カーネル未起動＝待つ相手が居ない（p74 の「止めると完走しない」が消える）
 *    4. CPU0 のみ・1 回だけ（スレーブは start.S のスレーブ分岐でここへ来ない）
 *    5. `target_mprc_initialize()`（CPU1 解放）より前＝**単一コア**
 *    6. CPU クロック昇圧（`esp32s3_cpu_clock_boost_pll()`）より後
 *       ＝IDF の `esp_clk_init()` → `esp_psram_init()` と同じ順序
 *    7. `chip_rom_libc_init()` より後＝ROM newlib の syscall table が張られている
 *
 *  【出力】この地点では `syslog` も SIO も使えないので **ROM の `esp_rom_printf`**
 *  （UART0 直書き）を使う。成功・失敗のどちらでも必ず出す。
 *  万一この中でハングしても、**どこまで進んだかが行として残る**ようにしてある
 *  （「起動しなくなった」を「どこで止まったか分からない」にしないため）。
 *
 *  注意: ここでは `loc_cpu()` を使わない。カーネル未起動でありサービスコールは
 *  呼べないし、そもそも割込みは既に全禁止である（上の 2）。
 */
int				m5_psram_early_ran  = 0;	/*  早期 init が実行されたか（.bss） */
int				m5_psram_early_rc   = -1;	/*  esp_psram_init() の戻り値 */
unsigned int	m5_psram_early_size = 0U;	/*  esp_psram_get_size() の値 */
int				m5_psram_early_isinit = 0;	/*  早期 init 直後の esp_psram_is_initialized() */

/*
 *  ============================================================================
 *  part5c（2026-07-28）— **観測を取り戻す**：早期区間を Port C へ出す
 *  ============================================================================
 *
 *  【part5b で分かったこと（事実）】`esp_psram_init()` を早期段で呼ぶと**起動前に死ぬ**
 *  （採取 0 バイト・n=2）。しかも `esp_rom_printf` で出したはずの `[PSRAMEARLY]` は
 *  **正常起動した run（D1/D2）でも 1 行も採れていなかった**。
 *
 *  【なぜ採れなかったのか — 推測ではなく構造で説明できる】
 *  観測は **Grove Port C（GPIO17/18）に外付けした CP2102** で採る。U0TXD が
 *  GPIO17/18 へ**複製される**のは、アプリの `m5_route_u0txd_portc()`（main_task 冒頭）が
 *  GPIO マトリクスを張った**後**である。早期段はその**前**なので、UART0 へ書いた文字は
 *  既定パッド G43 にしか出ない＝**観測系には原理的に届かない**。
 *  これは「ROM printf がカーネル非依存かどうか」とは無関係の、**配線の話**である。
 *
 *  【対処】早期 init の**冒頭で自分で経路を張る**。ブートローダが UART0 を
 *  115200/8N1 で既に初期化している（`seam_s3_lx7` bootloader の sdkconfig:
 *  `CONFIG_ESP_CONSOLE_UART_DEFAULT=1` / `UART_NUM=0` / `BAUDRATE=115200`。
 *  `m5_cores3_eval.c` の同関数のコメントと同じ一次情報）ので、
 *  **UART0 本体の設定は不要で、GPIO マトリクスを 6 レジスタ書くだけ**で済む。
 *  書くのは診断用複製ピン（17/18）だけで、M5GFX が機能に使うピン
 *  （11,12=I2C／35,36,37=SPI）とは重ならない。
 *
 *  【出力手段】`esp_rom_printf` は使わない（ROM のコンソール選択に依存し、
 *  USB-Serial-JTAG 側へ出ている可能性を排除できない）。**UART0 の FIFO へ直接**
 *  書く（`chip_serial.c` の `esp32s3_uart0_putc` と同じ方式・同じレジスタ）。
 *  ただしスピンは **有界**にする（`m5_diag.c` の `m5_putc_now` と同じ理由：
 *  計装自身がハングしたら、それこそ何も分からなくなる）。
 */
#define M5_PSE_UART0_FIFO		0x60000000U		/* uart_reg.h:  UART_FIFO_REG(0)   */
#define M5_PSE_UART0_STATUS		0x6000001CU		/* uart_reg.h:672 UART_STATUS_REG(0) */
#define M5_PSE_TXFIFO_CNT_S		16U
#define M5_PSE_TXFIFO_CNT_V		0x3FFU
#define M5_PSE_TXFIFO_MAX		100U
#define M5_PSE_SPIN_MAX			200000U			/* ≒25ms＠160MHz。「永久」ではない */

/*  GPIO マトリクス（番地の出典は m5_cores3_eval.c の同名マクロと同一）。 */
#define M5_PSE_GPIO_BASE		0x60004000U								/* reg_base.h:9     */
#define M5_PSE_GPIO_EN_W1TS		(M5_PSE_GPIO_BASE + 0x24U)				/* gpio_reg.h:117   */
#define M5_PSE_GPIO_OUT_SEL(n)	(M5_PSE_GPIO_BASE + 0x554U + (uint32_t)(n) * 4U)	/* gpio_reg.h:7789 */
#define M5_PSE_IOMUX_GPIO17		0x60009048U								/* io_mux_reg.h:288 */
#define M5_PSE_IOMUX_GPIO18		0x6000904CU								/* io_mux_reg.h:293 */
#define M5_PSE_PIN_FUNC_GPIO	1U										/* io_mux_reg.h:140 */
#define M5_PSE_MCU_SEL_S		12U										/* io_mux_reg.h:65  */
#define M5_PSE_U0TXD_OUT_IDX	12U										/* gpio_sig_map.h:31 */

static void
m5_pse_route_portc(void)
{
	static const uint32_t	iomux[2] = { M5_PSE_IOMUX_GPIO17, M5_PSE_IOMUX_GPIO18 };
	static const uint32_t	pin[2]   = { 17U, 18U };
	unsigned int			i;
	uint32_t				v;

	for (i = 0U; i < 2U; i++) {
		v = sil_rew_mem((const uint32_t *) iomux[i]);
		v &= ~(7U << M5_PSE_MCU_SEL_S);
		v |= (M5_PSE_PIN_FUNC_GPIO << M5_PSE_MCU_SEL_S);
		sil_wrw_mem((uint32_t *) iomux[i], v);
		sil_wrw_mem((uint32_t *) M5_PSE_GPIO_OUT_SEL(pin[i]), M5_PSE_U0TXD_OUT_IDX);
		sil_wrw_mem((uint32_t *) M5_PSE_GPIO_EN_W1TS, 1U << pin[i]);
	}
}

static void
m5_pse_putc(char c)
{
	uint32_t	spin = 0U;
	uint32_t	cnt;

	do {
		cnt = (sil_rew_mem((const uint32_t *) M5_PSE_UART0_STATUS)
			   >> M5_PSE_TXFIFO_CNT_S) & M5_PSE_TXFIFO_CNT_V;
		if (cnt < M5_PSE_TXFIFO_MAX) {
			sil_wrw_mem((uint32_t *) M5_PSE_UART0_FIFO, (uint32_t) (uint8_t) c);
			return;
		}
		spin++;
	} while (spin < M5_PSE_SPIN_MAX);
	/*  掃けない＝UART0 が死んでいる。文字は捨てるが必ず戻る。 */
}

static void
m5_pse_puts(const char *s)
{
	while (*s != '\0') {
		m5_pse_putc(*s++);
	}
}

static void
m5_pse_hex(uint32_t v)
{
	static const char	hexd[] = "0123456789abcdef";
	int					i;

	m5_pse_putc('0');
	m5_pse_putc('x');
	for (i = 28; i >= 0; i -= 4) {
		m5_pse_putc(hexd[(v >> i) & 0xFU]);
	}
}

/*  1 行 = タグ＋16 進 1 語（改行つき）。 */
static void
m5_pse_line(const char *tag, uint32_t v)
{
	m5_pse_puts(tag);
	m5_pse_hex(v);
	m5_pse_putc('\r');
	m5_pse_putc('\n');
}

/*
 *  ============================================================================
 *  パン屑（`.diag_noinit`）— UART に依存しない「どこまで進んだか」
 *  ============================================================================
 *  【なぜ UART があるのに要るか】UART 経路が張れなかった／FIFO が掃けなかった
 *  ときに、**出力が無いこと**と**そこへ到達しなかったこと**を区別できないから。
 *  領域は `m5_diag.c` の SURV と同じ `.diag_noinit`（NOLOAD かつ start.S の
 *  BSS クリア範囲 [__bss_start, __bss_end) の**外**。`esp32s3_xip_m5.ld:311-338`）。
 *  SURV とは**別の変数**であり、SURV のレイアウト前提（自身の magic＋checksum で
 *  自己完結する）には触れない。
 *
 *  【偶然の残留と区別する】マジック 2 語で挟み、段番号は XOR して格納する。
 *  **保持されるかどうかは仮定しない**：早期 init の冒頭で**前回の記録を読んで出力**し、
 *  それから新しい記録を始める。⇒ 保持されるなら「前回どこで死んだか」が出るし、
 *  保持されないなら `prev_magic=NG` が出る。どちらに転んでも事実が 1 つ増える。
 */
#if defined(TOPPERS_M5_SURV_NOINIT)
#define M5_PSE_ATTR		__attribute__((section(".diag_noinit")))
#else
#define M5_PSE_ATTR
#endif

#define M5_PSE_MAGIC0	0x50534531U		/* "PSE1" */
#define M5_PSE_MAGIC1	0x1E5A3C7BU
#define M5_PSE_XOR		0xA5A5A5A5U

typedef struct {
	uint32_t	magic0;
	uint32_t	stage_x;	/* 段番号 ^ M5_PSE_XOR */
	uint32_t	aux0;
	uint32_t	aux1;
	uint32_t	seq;
	uint32_t	magic1;
} m5_pse_t;

static m5_pse_t		m5_pse M5_PSE_ATTR;

/*  段番号（各段の**直前**に刻む）。値の意味は part5c-ac.md の表が正。 */
#define M5_PSE_S_ENTER			1U		/* early_init に入った                        */
#define M5_PSE_S_MMUINIT		2U		/* esp_mmu_map_init() を呼ぶ直前              */
#define M5_PSE_S_MMUINIT_DONE	3U		/* esp_mmu_map_init() から戻った              */
#define M5_PSE_S_RESERVE_OURS		8U	/* part5c 対処: 我々の窓を予約する直前       */
#define M5_PSE_S_RESERVE_OURS_DONE	9U	/* 同・完了（a0=1 なら予約できた）             */
#define M5_PSE_S_PSINIT			4U		/* esp_psram_init() を呼ぶ直前                */
#define M5_PSE_S_PSINIT_DONE	5U		/* esp_psram_init() から戻った                */
#define M5_PSE_S_SIZE_DONE		6U		/* size / is_initialized を読み終えた         */
#define M5_PSE_S_END			7U		/* early_init を抜ける直前                    */
/*  --- 以下は --wrap が刻む（IDF のソースは 1 行も変更していない）--- */
#define M5_PSE_S_IMPL_EN		10U
#define M5_PSE_S_IMPL_EN_R		11U
#define M5_PSE_S_PHYS			12U
#define M5_PSE_S_PHYS_R			13U
#define M5_PSE_S_AVAIL			14U
#define M5_PSE_S_AVAIL_R		15U
#define M5_PSE_S_MAXFREE		16U
#define M5_PSE_S_MAXFREE_R		17U
#define M5_PSE_S_RESERVE		18U
#define M5_PSE_S_RESERVE_R		19U
#define M5_PSE_S_MAPREG			20U
#define M5_PSE_S_MAPREG_R		21U
#define M5_PSE_S_MBINIT			22U
#define M5_PSE_S_MBINIT_R		23U
/*  --- part5d: `mmu_hal_map_region` の中を **もう 1 段だけ** 割る ---
 *  part5c は「stage=0x14(ENTER) の次が出ない」までしか言えず、
 *  死点が `mmu_hal_check_valid_ext_vaddr_region`（＝MMU 書換えの**前**）なのか
 *  `mmu_ll_write_entry` のループ（＝書換えの**最中**）なのかを**区別できなかった**。
 *  ⇒ 我々の側で `check_valid` を**先に自分で呼び**、その前後に段を刻む。 */
#define M5_PSE_S_PRECHK			24U		/* check_valid を我々が呼ぶ直前     */
#define M5_PSE_S_PRECHK_R		25U		/* 同・戻った（a0=結果）            */
#define M5_PSE_S_REAL_CALL		26U		/* __real_mmu_hal_map_region の直前 */
/*  --- part5j（2026-07-28）: **段 27〜37（BC1〜BC9・BC5B・BC5C）は撤去した** ---
 *
 *  【なぜ在ったか】part5e〜part5g で「PSRAM 無音ハングの死点」を二分するために、
 *  `software_init_hook` を抜けた後〜`start_dispatch` までを 9 点で割っていた。
 *  【なぜ撤去したか】part5h で死点が 1 命令（`enable_int(5)` の `wsr.intenable`）まで
 *  落ち、真因（`__atomic_fetch_*_8` の `unl_cpu()`）が特定され、part5i で根治が
 *  実機 6/6 で検証された。**二分探索のパン屑は役目を終えた**。
 *  残したのは「二分するための点」ではなく「**invariant が破れたら叫ぶ計器**」の方である
 *  （`pseleave` ＋ `config_int` の `m5_psram_intcheck()` ＋ `target_hrt_initialize` の
 *  `m5_psram_hrtcheck()`）。計器は stage を**刻まない**（下の注意を参照）。
 *
 *  【二度と踏まないための注意】`psearly` の判定は
 *  「**`M5_PSE_S_END` の後は誰も stage を刻まない**」ことを前提にしている。
 *  BC1〜BC9 はこの前提を壊し、`psearly=FAIL_STAGE_MISMATCH` を招いた（part5i §1）。
 *  ⇒ **END より後に `m5_pse_mark()`／`m5_pse_step()` を呼ぶ計装を足してはならない。**
 *  足すなら `m5_pse_puts()` 系（出力だけ）にすること。
 *
 *  --- 死因そのもの --- */
#define M5_PSE_S_ASSERT_TOPPERS	90U		/* TOPPERS assert（syslog_wri_log→while(1)） */
#define M5_PSE_S_ASSERT_NEWLIB	91U		/* newlib __assert_func                       */

/*  早期区間かどうか（ラッパは、この窓の外では素通しにする）。 */
static volatile int		m5_pse_active;

static void
m5_pse_mark(uint32_t stage, uint32_t a0, uint32_t a1)
{
	m5_pse.magic0  = M5_PSE_MAGIC0;
	m5_pse.magic1  = M5_PSE_MAGIC1;
	m5_pse.stage_x = stage ^ M5_PSE_XOR;
	m5_pse.aux0    = a0;
	m5_pse.aux1    = a1;
	m5_pse.seq++;
}

/*  記録が有効か（0=有効／1=マジック不一致）。 */
static unsigned int
m5_pse_check(void)
{
	return(((m5_pse.magic0 == M5_PSE_MAGIC0) && (m5_pse.magic1 == M5_PSE_MAGIC1))
		   ? 0U : 1U);
}

static uint32_t
m5_pse_stage(void)
{
	return(m5_pse.stage_x ^ M5_PSE_XOR);
}

/*
 *  ============================================================================
 *  part5h（2026-07-28）— CPU 状態の読み返し（part5g の実測を受けて）
 *  ============================================================================
 *  【part5g の実測（確定事実・n=2 バイト同一）】`config_int` 1 回目の
 *  `enable_int(5)` の直前で `PS = 0x00060d20` ＝ **`PS.INTLEVEL = 0`**。
 *  `_start` の `rsil a2,15`（`start.S:127`）以降 15 のはずだったのに 0 である。
 *  ⇒ **どこで 0 になったのか**を突き止めるのが part5h の主目的。
 *
 *  【設計】新しい観測点は増やさない。**既存の `m5_pse_step()` が出す全 stage 行に
 *  `ps=` と `ie=`(INTENABLE) を足す**だけで、`m5_psram_early_init()` の全区間
 *  （stage 0x01 → 0x07、約 25 行）が **PS のビセクトになる**。
 *  ⇒ stage 0x01 で既に 0 なら原因は early init より前（`flash_xip_map` /
 *     `hardware_init_hook` / `chip_rom_libc_init`）、途中で 0 に変わるなら
 *     **その IDF 呼出しが犯人**である。1 個のバイナリの中で完結する。
 */
static uint32_t
m5_pse_rsr_ps_raw(void)
{
	uint32_t	v;

	Asm("rsr.ps %0" : "=a"(v));
	return(v);
}

static uint32_t
m5_pse_rsr_intenable_raw(void)
{
	uint32_t	v;

	Asm("rsr.intenable %0" : "=a"(v));
	return(v);
}

/*
 *  part5j: `psearly` を**定数を焼き込まずに**反証可能にするための控え（.bss）。
 *
 *  【何を検査したいのか】`.diag_noinit` の記録が、早期 init を抜けた後
 *  （＝カーネル初期化〜`main_task` の間）に**誰にも壊されていない**こと。
 *  【なぜ「期待 seq」を定数で書かないのか】part5i の `FAIL_STAGE_MISMATCH` は
 *  まさに「期待値を定数で持っていたら、計装を足したときに前提が陳腐化した」事故である。
 *  ⇒ **期待値は実行時に自分で採る**。END を刻んだ瞬間の `seq` を控え、
 *    タスク文脈で読み直した値と突き合わせる。定数が無いので陳腐化しない。
 *  【なぜ別の記憶域か】控えは `.bss`（通常のゼロクリア領域）、記録は `.diag_noinit`
 *  （NOLOAD・BSS クリア範囲の外）。**記憶域が別だからこそ差が出る**——
 *  同じ領域に置いたら、その領域が壊れたときに控えも一緒に壊れて検出できない。
 */
static uint32_t		m5_pse_expect_seq;		/* END を刻んだ時点の seq（.bss） */
static int			m5_pse_expect_valid;	/* 上が有効か（.bss）             */

/*  段を刻み、同時に 1 行出す（記録と出力を必ず対にする）。 */
static void
m5_pse_step(const char *tag, uint32_t stage, uint32_t a0, uint32_t a1)
{
	m5_pse_mark(stage, a0, a1);
	/*
	 *  END を刻んだ瞬間の seq を控える。早期 init の**どの return 経路**
	 *  （予約失敗で skip した経路を含む）でも必ず通るよう、ここ 1 か所で行う
	 *  （呼出し側に書くと片方を書き忘れる）。
	 */
	if (stage == M5_PSE_S_END) {
		m5_pse_expect_seq   = m5_pse.seq;
		m5_pse_expect_valid = 1;
	}
	m5_pse_puts("[PSE] stage=");
	m5_pse_hex(stage);
	m5_pse_puts(" ");
	m5_pse_puts(tag);
	m5_pse_puts(" a0=");
	m5_pse_hex(a0);
	m5_pse_puts(" a1=");
	m5_pse_hex(a1);
	/*  part5h: 全 stage 行に CPU 状態を付ける（PS ビセクト）。 */
	m5_pse_puts(" ps=");
	m5_pse_hex(m5_pse_rsr_ps_raw());
	m5_pse_puts(" ie=");
	m5_pse_hex(m5_pse_rsr_intenable_raw());
	m5_pse_putc('\r');
	m5_pse_putc('\n');
}

/*
 *  part5j: `m5_pse_cpu_state()`（BC1〜BC9 専用の 1 行 CPU 状態）は
 *  パン屑ごと撤去した。残った計器（`m5_psram_intcheck`／`m5_psram_hrtcheck`）は
 *  それぞれ自分に必要な列だけを出す。
 */

/*
 *  ============================================================================
 *  --wrap 群 — `esp_psram_init()` の**内部**を段に割る
 *  ============================================================================
 *  IDF のソースは 1 行も変更していない。包めるのは `ps_psram.o` にとって
 *  **未定義参照**である関数だけである（`nm -u ps_psram.o` で実測して選んだ。
 *  `s_psram_chip_init` / `s_psram_mapping` は static で、しかも
 *  `esp_psram_init` へインライン展開されているので包めない＝**その内側は
 *  下の cross-TU 呼出しの位置でしか割れない**）。
 *
 *  `syslog_wri_log` を包む理由（part5b の第一容疑を**直接**検査する）:
 *  `t_stddef.h:242` が `assert()` を再定義しており、失敗すると
 *      TOPPERS_assert_fail(...)  → t_syslog_3(LOG_EMERG, LOG_TYPE_ASSERT, file,line,exp)
 *                                → syslog_wri_log()      ← カーネルサービス
 *      TOPPERS_assert_abort()    → while (1) ;           ← **無限ループ**
 *  となる（`target_stddef.h:31`。逆アセンブルでも `call8 syslog_wri_log` の直後が
 *  `j <自分>` になっていることを実測済み）。つまり早期段で assert が発火すると
 *  **無音のまま永久に止まる**——part5b の「採取 0 バイト」と症状が完全に一致する。
 *  ⇒ 早期窓の中で `syslog_wri_log` が呼ばれたら、**file / line / exp をその場で
 *  UART へ出す**（`__real_` は呼ばない＝カーネル未起動でサービスを叩かない）。
 *  早期窓の外では**素通し**なので、通常のログは 1 行も変わらない。
 */
extern ER		__real_syslog_wri_log(uint_t prio, const SYSLOG *p_syslog);
extern void		__real___assert_func(const char *file, int line,
									 const char *func, const char *expr);
extern int		__real_esp_psram_impl_enable(void);
extern int		__real_esp_psram_impl_get_physical_size(uint32_t *out_size_bytes);
extern int		__real_esp_psram_impl_get_available_size(uint32_t *out_size_bytes);
extern int		__real_esp_psram_mspi_mb_init(void);
extern int		__real_esp_mmu_map_get_max_consecutive_free_block_size(int caps, int target,
																	  size_t *out_len);
extern int		__real_esp_mmu_map_reserve_block_with_caps(size_t size, int caps, int target,
														   const void **out_ptr);
extern void		__real_mmu_hal_map_region(uint32_t mmu_id, int mem_type, uint32_t vaddr,
										  uint32_t paddr, uint32_t len, uint32_t *out_len);

/*
 *  part5d: `mmu_hal.c` の中で `mmu_hal_map_region()` が **最初に**呼ぶ関数。
 *  `--wrap` では包めない（同一 TU 内の参照なのでリンカから見て未定義ではない）。
 *  しかし **global シンボル**（`nm ps_mmu_hal.o` に ` T ` で実在）なので、
 *    我々が**自分で呼ぶ**ことはできる。これで「死点が check_valid の中かどうか」を
 *    段として観測できる。戻り値は `bool`（呼出し先で `extui a2,a2,0,1` 済み）。
 */
extern int		mmu_hal_check_valid_ext_vaddr_region(uint32_t mmu_id, uint32_t vaddr,
													 uint32_t len, int type);
#define M5_PSE_MMU_VADDR_BOTH	3		/* MMU_VADDR_DATA(1) | MMU_VADDR_INSTRUCTION(2) */

ER		__wrap_syslog_wri_log(uint_t prio, const SYSLOG *p_syslog);
ER
__wrap_syslog_wri_log(uint_t prio, const SYSLOG *p_syslog)
{
	if ((m5_pse_active != 0) && (p_syslog != NULL)) {
		m5_pse_mark(M5_PSE_S_ASSERT_TOPPERS,
					(uint32_t) p_syslog->logpar[1], (uint32_t) p_syslog->logtype);
		m5_pse_puts("\r\n[PSE] ASSERT (TOPPERS assert → while(1)) \r\n");
		m5_pse_line("[PSE]   logtype(2=ASSERT)=", (uint32_t) p_syslog->logtype);
		/*  logpar の**中身が文字列である保証は logtype==ASSERT のときだけ**である。
		 *  それ以外（COMMENT 等）で文字列として読むと、計装自身が野良番地を辿って
		 *  例外を起こしかねない。16 進で出すに留める。 */
		if (p_syslog->logtype == LOG_TYPE_ASSERT) {
			m5_pse_puts("[PSE]   file=");
			m5_pse_puts((const char *)(uintptr_t) p_syslog->logpar[0]);
			m5_pse_putc('\r');
			m5_pse_putc('\n');
			m5_pse_line("[PSE]   line=", (uint32_t) p_syslog->logpar[1]);
			m5_pse_puts("[PSE]   exp=");
			m5_pse_puts((const char *)(uintptr_t) p_syslog->logpar[2]);
			m5_pse_putc('\r');
			m5_pse_putc('\n');
			m5_pse_puts("[PSE] VERDICT psedeath=ASSERT_TOPPERS\r\n");
		}
		else {
			m5_pse_line("[PSE]   logpar0=", (uint32_t) p_syslog->logpar[0]);
			m5_pse_line("[PSE]   logpar1=", (uint32_t) p_syslog->logpar[1]);
			m5_pse_line("[PSE]   logpar2=", (uint32_t) p_syslog->logpar[2]);
			m5_pse_puts("[PSE] VERDICT psedeath=SYSLOG_NONASSERT\r\n");
		}
		/*  __real_ は呼ばない（カーネル未起動）。assert 経路の呼出し元は
		 *  この直後に while(1) へ落ちる——そこが死点であることは既に線に出ている。 */
		return(E_OK);
	}
	return(__real_syslog_wri_log(prio, p_syslog));
}

void	__wrap___assert_func(const char *file, int line, const char *func, const char *expr);
void
__wrap___assert_func(const char *file, int line, const char *func, const char *expr)
{
	if (m5_pse_active != 0) {
		m5_pse_mark(M5_PSE_S_ASSERT_NEWLIB, (uint32_t) line, (uint32_t) file);
		m5_pse_puts("\r\n[PSE] ASSERT (newlib __assert_func) \r\n");
		m5_pse_puts("[PSE]   file=");
		m5_pse_puts((file != NULL) ? file : "(null)");
		m5_pse_putc('\r');
		m5_pse_putc('\n');
		m5_pse_line("[PSE]   line=", (uint32_t) line);
		m5_pse_puts("[PSE]   exp=");
		m5_pse_puts((expr != NULL) ? expr : "(null)");
		m5_pse_putc('\r');
		m5_pse_putc('\n');
		m5_pse_puts("[PSE] VERDICT psedeath=ASSERT_NEWLIB\r\n");
	}
	__real___assert_func(file, line, func, expr);
}

int		__wrap_esp_psram_impl_enable(void);
int
__wrap_esp_psram_impl_enable(void)
{
	int	rc;

	if (m5_pse_active == 0) {
		return(__real_esp_psram_impl_enable());
	}
	m5_pse_step("esp_psram_impl_enable ENTER", M5_PSE_S_IMPL_EN, 0U, 0U);
	rc = __real_esp_psram_impl_enable();
	m5_pse_step("esp_psram_impl_enable RETURN", M5_PSE_S_IMPL_EN_R, (uint32_t) rc, 0U);
	return(rc);
}

int		__wrap_esp_psram_impl_get_physical_size(uint32_t *out_size_bytes);
int
__wrap_esp_psram_impl_get_physical_size(uint32_t *out_size_bytes)
{
	int	rc;

	if (m5_pse_active == 0) {
		return(__real_esp_psram_impl_get_physical_size(out_size_bytes));
	}
	m5_pse_step("impl_get_physical_size ENTER", M5_PSE_S_PHYS, 0U, 0U);
	rc = __real_esp_psram_impl_get_physical_size(out_size_bytes);
	m5_pse_step("impl_get_physical_size RETURN", M5_PSE_S_PHYS_R, (uint32_t) rc,
				(out_size_bytes != NULL) ? *out_size_bytes : 0xFFFFFFFFU);
	return(rc);
}

int		__wrap_esp_psram_impl_get_available_size(uint32_t *out_size_bytes);
int
__wrap_esp_psram_impl_get_available_size(uint32_t *out_size_bytes)
{
	int	rc;

	if (m5_pse_active == 0) {
		return(__real_esp_psram_impl_get_available_size(out_size_bytes));
	}
	m5_pse_step("impl_get_available_size ENTER", M5_PSE_S_AVAIL, 0U, 0U);
	rc = __real_esp_psram_impl_get_available_size(out_size_bytes);
	m5_pse_step("impl_get_available_size RETURN", M5_PSE_S_AVAIL_R, (uint32_t) rc,
				(out_size_bytes != NULL) ? *out_size_bytes : 0xFFFFFFFFU);
	return(rc);
}

int		__wrap_esp_psram_mspi_mb_init(void);
int
__wrap_esp_psram_mspi_mb_init(void)
{
	int	rc;

	if (m5_pse_active == 0) {
		return(__real_esp_psram_mspi_mb_init());
	}
	m5_pse_step("esp_psram_mspi_mb_init ENTER", M5_PSE_S_MBINIT, 0U, 0U);
	rc = __real_esp_psram_mspi_mb_init();
	m5_pse_step("esp_psram_mspi_mb_init RETURN", M5_PSE_S_MBINIT_R, (uint32_t) rc, 0U);
	return(rc);
}

int		__wrap_esp_mmu_map_get_max_consecutive_free_block_size(int caps, int target,
															   size_t *out_len);
int
__wrap_esp_mmu_map_get_max_consecutive_free_block_size(int caps, int target, size_t *out_len)
{
	int	rc;

	if (m5_pse_active == 0) {
		return(__real_esp_mmu_map_get_max_consecutive_free_block_size(caps, target, out_len));
	}
	m5_pse_step("mmu_map_max_free ENTER", M5_PSE_S_MAXFREE, (uint32_t) caps, (uint32_t) target);
	rc = __real_esp_mmu_map_get_max_consecutive_free_block_size(caps, target, out_len);
	m5_pse_step("mmu_map_max_free RETURN", M5_PSE_S_MAXFREE_R, (uint32_t) rc,
				(out_len != NULL) ? (uint32_t) *out_len : 0xFFFFFFFFU);
	return(rc);
}

int		__wrap_esp_mmu_map_reserve_block_with_caps(size_t size, int caps, int target,
												   const void **out_ptr);
int
__wrap_esp_mmu_map_reserve_block_with_caps(size_t size, int caps, int target,
										   const void **out_ptr)
{
	int	rc;

	if (m5_pse_active == 0) {
		return(__real_esp_mmu_map_reserve_block_with_caps(size, caps, target, out_ptr));
	}
	m5_pse_step("mmu_map_reserve ENTER", M5_PSE_S_RESERVE, (uint32_t) size, (uint32_t) caps);
	rc = __real_esp_mmu_map_reserve_block_with_caps(size, caps, target, out_ptr);
	m5_pse_step("mmu_map_reserve RETURN", M5_PSE_S_RESERVE_R, (uint32_t) rc,
				((out_ptr != NULL) && (*out_ptr != NULL)) ? (uint32_t)(uintptr_t) *out_ptr : 0U);
	return(rc);
}

/*
 *  ============================================================================
 *  part5c で確定した死因と、その対処
 *  ============================================================================
 *
 *  【実測した死に方（run1・`part5c.md` §1）】
 *      stage=0x11 mmu_map_max_free RETURN a1=0x02000000   ← 空きが **32MB 丸ごと**
 *      stage=0x13 mmu_map_reserve  RETURN a1=0x3c000000   ← **窓の先頭**を配られた
 *      stage=0x14 mmu_hal_map_region vaddr=0x3c000000 len=0x00800000 paddr=0
 *      stage=0x15 …RETU^%EU<化けた>…                      ← **rodata が消えた**
 *      Guru Meditation (LoadProhibited) EXCCAUSE=0x1c EXCVADDR=0
 *  DROM は `0x3C100000..0x3C11B244` にある ⇒ **map した 8MB の中に入っている**。
 *  ⇒ 死因は「**PSRAM を我々の DROM の上に貼った**」であり、
 *     `esp_psram_init()` の中の 1 行（`mmu_hal_map_region`）が実行された瞬間である。
 *
 *  【なぜ予約が効かなかったか — 実測で特定した】
 *  `esp_mmu_map.c` の `s_reserve_irom_region()` / `s_reserve_drom_region()` は
 *  **`#if CONFIG_APP_BUILD_USE_FLASH_SECTIONS` の中**にある（`esp_mmu_map.c:124,190`）。
 *  `build_psram_lib_espidf_esp32s3.sh` はこのマクロを与えていない。
 *  **実測の証拠**: `nm -u esp/lib/psram_esp32s3_espidf/obj/ps_mmu_map.o` に
 *    `_rodata_reserved_start` / `_instruction_reserved_start` が**1 つも無い**
 *    ＝予約コードは**コンパイルされていない**。
 *  ⇒ リンカ側で 4 本のシンボルを定義した対策（`esp32s3_xip*.ld:178-181`）は
 *    **誰にも読まれていなかった**。「シンボルを定義した」は「効いている」ではない。
 *  ⇒ part5b の D2（`esp_mmu_map_init()` だけなら安全）は**真だが空虚**だった——
 *    安全だったのは、その関数が**何もしていなかった**からである。
 *
 *  【対処（M5_PSRAM ガードの内側で完結する）】
 *  マクロを足して IDF の予約を復活させる道も考えられるが、IDF の予約は
 *  「region の先頭から長さぶん free_head を進める」だけで、**我々の DROM が
 *  region 先頭から 1MB 離れている**本レイアウトでは**足りない**（先頭 0x60000 しか
 *  除外されず、0x3C100000 の DROM はやはり配られる）。
 *  ⇒ **我々が自分で、region 先頭から DROM/IROM の終端までを丸ごと予約する。**
 *  公開 API `esp_mmu_map_reserve_block_with_caps()` は free_head を進めるだけなので
 *  （`esp_mmu_map.c` を読んで確認）、これで PSRAM は必ずその上へ載る。
 *  libpsram も IDF も ld も 1 行も変えない。
 */
extern char		_rodata_reserved_start;			/* ld: = _flash_rodata_start */
extern char		_rodata_reserved_end;
extern char		_instruction_reserved_start;	/* ld: = _flash_text_start   */
extern char		_instruction_reserved_end;

/*  soc/ext_mem_defs.h:84  SOC_MMU_LINEAR_ADDR_MASK（ESP32-S3）。
 *  IBUS(0x42……) と DBUS(0x3C……) は**同じ linear 空間**を共有するので、
 *  重なり判定はこのマスクを掛けた linear 番地で行う。 */
#define M5_PSE_LADDR_MASK		0x01FFFFFFU
#define M5_PSE_MMU_PAGE			0x00010000U		/* CONFIG_MMU_PAGE_SIZE = 64KB */
/*  hal/mmu_types.h: READ|WRITE|32BIT|8BIT = 0x1e ／ MMU_TARGET_PSRAM0 = 2。
 *  実測: 本 run の psram 自身の呼出しも caps=0x1e / target=0x2 だった。 */
#define M5_PSE_CAPS				0x1EU
#define M5_PSE_TARGET_PSRAM0	0x02U

static uint32_t
m5_pse_align_up(uint32_t v, uint32_t a)
{
	return((v + a - 1U) & ~(a - 1U));
}

/*  我々の flash マッピング（IROM/DROM）の linear 終端。 */
static uint32_t
m5_pse_flash_end_laddr(void)
{
	uint32_t	d = (uint32_t) &_rodata_reserved_end      & M5_PSE_LADDR_MASK;
	uint32_t	i = (uint32_t) &_instruction_reserved_end & M5_PSE_LADDR_MASK;

	return((d > i) ? d : i);
}

/*  0=予約できた／1=予約に失敗した（失敗したら PSRAM の map は**させない**）。 */
static int		m5_pse_reserve_ok;

/*
 *  実際に map された PSRAM の窓（2026-07-28・段階2b-2）。
 *  **番地を焼き込まない**ための唯一の情報源である。
 *  【なぜ焼き込めないか】map 先は `align_up(max(rodata_end, irom_end), 64KB)` で決まり、
 *  **rodata が増えるたびに動く**（段階1→2b-1 で実際に 0x3c120000→0x3c130000 へ動いた）。
 *  ⇒ 固定値を書くと、次に誰かが文字列を 1 つ足した日に**静かにずれる**。
 *  `__wrap_mmu_hal_map_region()` が **実際に map する瞬間の値**を控えるので、
 *    「設定値」ではなく「事実」である。
 *  `.bss`（早期 init は BSS クリアより後・part5c/5d）なのでカーネル起動を跨いで生きる。
 */
static uint32_t	m5_psram_win_base;
static uint32_t	m5_psram_win_len;

int		m5_psram_window(uint32_t *base, uint32_t *len);
int
m5_psram_window(uint32_t *base, uint32_t *len)
{
	if (m5_psram_win_len == 0U) {
		return(0);			/* まだ map されていない（0 を返す＝使わせない） */
	}
	if (base != NULL) { *base = m5_psram_win_base; }
	if (len  != NULL) { *len  = m5_psram_win_len;  }
	return(1);
}

static void
m5_pse_reserve_our_flash_window(void)
{
	const void	*p     = NULL;
	uint32_t	need_l = m5_pse_align_up(m5_pse_flash_end_laddr(), M5_PSE_MMU_PAGE);
	int			rc;

	m5_pse_line("[PSE] 予約: _rodata_reserved_start=", (uint32_t) &_rodata_reserved_start);
	m5_pse_line("[PSE] 予約: _rodata_reserved_end  =", (uint32_t) &_rodata_reserved_end);
	m5_pse_line("[PSE] 予約: _instruction_reserved_end=", (uint32_t) &_instruction_reserved_end);
	m5_pse_line("[PSE] 予約: 先頭から予約する長さ(linear)=", need_l);

	rc = __real_esp_mmu_map_reserve_block_with_caps((size_t) need_l, (int) M5_PSE_CAPS,
												   (int) M5_PSE_TARGET_PSRAM0, &p);
	m5_pse_line("[PSE] 予約: rc=", (uint32_t) rc);
	m5_pse_line("[PSE] 予約: 返った vaddr(期待=窓の先頭)=", (uint32_t)(uintptr_t) p);

	/*  「予約できたつもり」を排除する。返った番地が **linear 0**（＝窓の先頭）
	 *  でなければ、free_head は先頭に無かった＝この予約は我々の DROM を
	 *  覆っていない。そのときは PSRAM の map を**させない**。 */
	if ((rc == 0) && (p != NULL)
			&& ((((uint32_t)(uintptr_t) p) & M5_PSE_LADDR_MASK) == 0U)) {
		m5_pse_reserve_ok = 1;
		m5_pse_puts("[PSE] VERDICT psereserve=PASS_HEAD_RESERVED "
					"(窓の先頭から DROM/IROM の終端までを予約した"
					"＝PSRAM は必ずその上に載る)\r\n");
	}
	else {
		m5_pse_reserve_ok = 0;
		m5_pse_puts("[PSE] VERDICT psereserve=FAIL_NOT_AT_HEAD "
					"(free_head が窓の先頭に無い／予約に失敗した。"
					"このまま map させると rodata を壊すので**止める**)\r\n");
	}
}

void	__wrap_mmu_hal_map_region(uint32_t mmu_id, int mem_type, uint32_t vaddr,
								  uint32_t paddr, uint32_t len, uint32_t *out_len);
void
__wrap_mmu_hal_map_region(uint32_t mmu_id, int mem_type, uint32_t vaddr,
						  uint32_t paddr, uint32_t len, uint32_t *out_len)
{
	uint32_t	m0, m1, d0, d1, i0, i1;

	if (m5_pse_active == 0) {
		__real_mmu_hal_map_region(mmu_id, mem_type, vaddr, paddr, len, out_len);
		return;
	}
	m5_pse_step("mmu_hal_map_region ENTER (a0=vaddr a1=len)", M5_PSE_S_MAPREG, vaddr, len);
	m5_pse_line("[PSE]   paddr=", paddr);

	/*
	 *  インターロック（fail-closed）。
	 *  ここは「rodata を壊す」ことが**実際に起きた**唯一の地点である（part5c run1）。
	 *  ⇒ 重なるなら **__real_ を呼ばない**。「黙って壊す」を「大声で拒む」に変える。
	 *  これは計装ではなく**安全装置**なので、早期窓では常に効かせる。
	 */
	m0 = vaddr & M5_PSE_LADDR_MASK;
	m1 = m0 + len;
	d0 = (uint32_t) &_rodata_reserved_start      & M5_PSE_LADDR_MASK;
	d1 = (uint32_t) &_rodata_reserved_end        & M5_PSE_LADDR_MASK;
	i0 = (uint32_t) &_instruction_reserved_start & M5_PSE_LADDR_MASK;
	i1 = (uint32_t) &_instruction_reserved_end   & M5_PSE_LADDR_MASK;

	if (((m0 < d1) && (d0 < m1)) || ((m0 < i1) && (i0 < m1))) {
		m5_pse_line("[PSE]   重なり: map linear [", m0);
		m5_pse_line("[PSE]   重なり: map linear )", m1);
		m5_pse_line("[PSE]   重なり: DROM linear [", d0);
		m5_pse_line("[PSE]   重なり: DROM linear )", d1);
		m5_pse_line("[PSE]   重なり: IROM linear [", i0);
		m5_pse_line("[PSE]   重なり: IROM linear )", i1);
		m5_pse_puts("[PSE] VERDICT psemap=FAIL_WOULD_CLOBBER_FLASH "
					"(この map は我々の DROM/IROM を上書きする。**実行しない**。"
					"part5c run1 はここで rodata を失って死んだ)\r\n");
		if (out_len != NULL) {
			*out_len = 0U;
		}
		m5_pse_step("mmu_hal_map_region BLOCKED", M5_PSE_S_MAPREG_R, 0xDEADBEEFU, 0U);
		return;
	}

	m5_pse_puts("[PSE] VERDICT psemap=PASS_NO_OVERLAP "
				"(この map は DROM/IROM と重ならない)\r\n");

	/*  実際に map する窓を控える（段階2b-2。番地を焼き込まないための情報源）。 */
	m5_psram_win_base = vaddr;
	m5_psram_win_len  = len;

	/*
	 *  part5d: **ここから先を 1 段だけ細かくする**。
	 *  part5c の死は `__real_mmu_hal_map_region()` の中で、逆アセンブル上は
	 *  `mmu_hal_check_valid_ext_vaddr_region`（＝**MMU を 1 語も書く前**）だった。
	 *  しかしトレースは「stage=0x14 の次が無い」としか言えず、
	 *    「check_valid で死んだ」と「書換えループで死んだ」を**区別できなかった**。
	 *  ⇒ 我々が **同じ引数で check_valid を先に呼ぶ**。段は 3 つ増える:
	 *      0x18 まで出た … 我々の check_valid 呼出しの**中**で死んだ
	 *      0x19 まで出た … check_valid は通った（＝死点は書換えループ側）
	 *      0x1a まで出た … __real_ に入ってから死んだ
	 *      0x15 が出た   … 完走した
	 *  これは**観測を挿し込む**行為なので、無害であることを根拠つきで言う:
	 *    check_valid は `g_mmu_mem_regions`（const）を読んで比較するだけで、
	 *    ハードウェアも状態も一切触らない（`mmu_hal.c` を読んで確認）。
	 *    それでも「計装が観測対象を動かした」可能性は 0 ではない——
	 *      判定時は必ず part5c（この計装が無い版）の死に方と突き合わせること。
	 */
	m5_pse_step("mmu_hal_check_valid (ours) ENTER", M5_PSE_S_PRECHK, vaddr, len);
	{
		int	valid = mmu_hal_check_valid_ext_vaddr_region(mmu_id, vaddr, len,
														 M5_PSE_MMU_VADDR_BOTH);
		m5_pse_step("mmu_hal_check_valid (ours) RETURN (a0=valid)", M5_PSE_S_PRECHK_R,
					(uint32_t) valid, 0U);
	}

	m5_pse_step("about to call __real_mmu_hal_map_region", M5_PSE_S_REAL_CALL, vaddr, len);
	__real_mmu_hal_map_region(mmu_id, mem_type, vaddr, paddr, len, out_len);
	m5_pse_step("mmu_hal_map_region RETURN (a0=actual_mapped_len)", M5_PSE_S_MAPREG_R,
				(out_len != NULL) ? *out_len : 0xFFFFFFFFU, 0U);
}

/*
 *  ============================================================================
 *  part5d: 「IRAM へ移した」が**この実機バイナリで本当に効いているか**
 *  ============================================================================
 *  ld を直しただけでは「効いた」とは言えない（part5c で「シンボルを定義した」＝
 *  「効いている」ではなかったのと同じ型の罠）。**走っている番地を実行時に出す。**
 *
 *  S3 の番地: IRAM = 0x4037xxxx ／ flash(IROM XIP) = 0x420xxxxx。
 *  `mmu_hal_map_region` は `--wrap` されるので、**`__real_` の番地**を見る
 *  （`&mmu_hal_map_region` と書くと我々のラッパの番地になってしまう）。
 */
#define M5_PSE_IRAM_LO		0x40370000U
#define M5_PSE_IRAM_HI		0x40400000U

static void
m5_pse_report_hal_placement(void)
{
	uint32_t	a_map = (uint32_t)(uintptr_t) &__real_mmu_hal_map_region;
	uint32_t	a_chk = (uint32_t)(uintptr_t) &mmu_hal_check_valid_ext_vaddr_region;
	int			in_iram;

	m5_pse_line("[PSE] 配置: __real_mmu_hal_map_region=", a_map);
	m5_pse_line("[PSE] 配置: mmu_hal_check_valid_ext_vaddr_region=", a_chk);

	in_iram = ((a_map >= M5_PSE_IRAM_LO) && (a_map < M5_PSE_IRAM_HI)
			   && (a_chk >= M5_PSE_IRAM_LO) && (a_chk < M5_PSE_IRAM_HI)) ? 1 : 0;
	if (in_iram != 0) {
		m5_pse_puts("[PSE] VERDICT psehaliram=PASS_HAL_IN_IRAM "
					"(mmu_hal は IRAM に居る＝ld の移植が**この実機バイナリで**効いている。"
					"IDF の hal/linker.lf:5 `mmu_hal (noflash)` と同じ配置になった)\r\n");
	}
	else {
		m5_pse_puts("[PSE] VERDICT psehaliram=FAIL_HAL_IN_FLASH "
					"(mmu_hal がまだ flash に居る＝ld の移植が効いていない。"
					"この run の結果で「IRAM 移植仮説」を判定してはならない)\r\n");
	}
}

void	m5_psram_early_init(void);
void
m5_psram_early_init(void)
{
	int				rc;
	unsigned int	prev_ng;
	uint32_t		prev_stage, prev_a0, prev_a1, prev_seq;

	/*  1. まず経路を張る。これをしないと以降の 1 バイトも観測系に届かない。 */
	m5_pse_route_portc();

#ifdef M5_USE_ESP_SHIM
	/*
	 *  1.5 シムヒープを**ここで**初期化する（2026-07-28・段階2(b)）。
	 *
	 *  【なぜ要るか — 実測】`esp_mmu_map_init()` は内部で `heap_caps_calloc()` を呼ぶ
	 *  （`libpsram.a:ps_mmu_map.o` が `U heap_caps_calloc`＝実測）。合成構成では
	 *  `heap_caps_calloc` → `esp_shim_malloc` → `heap_area` へ写るので、
	 *  **この関数が動く時点でシムヒープが要る**。
	 *  しかし `esp_shim_initialize()` は `wifi_sta_run()` の中＝**遥か後**であり、
	 *    `main_task` の明示初期化ですら**まだ走っていない**（ここは sta_ker より前）。
	 *  ⇒ **最も早い利用者がここ**なので、ここで初期化する。
	 *
	 *  冪等なので `main_task` 側・`esp_shim_initialize()` 側は no-op になる。
	 *  `.bss` クリアはこれより前に済んでいる（part5c/5d で確定）ので、
	 *    ここで初期化した内容は**カーネル起動を跨いで生き残る**。
	 *  これを入れないと `esp_shim_malloc` の自己回復が働いて動きはするが、
	 *    `esp_shim_heap_early_alloc_count()` が 0 でなくなる＝**設計が破れている印**。
	 */
	{
		extern void	esp_shim_heap_init_once(void);

		esp_shim_heap_init_once();
	}
#endif /* M5_USE_ESP_SHIM */

	/*  2. **前回起動の**パン屑を、上書きする前に読んで出す。
	 *  これが「保持されるか」の positive/negative control そのものである
	 *  （保持されていれば前回の段が出る／されていなければ prev_magic_ng=1 が出る）。 */
	prev_ng    = m5_pse_check();
	prev_stage = m5_pse_stage();
	prev_a0    = m5_pse.aux0;
	prev_a1    = m5_pse.aux1;
	prev_seq   = m5_pse.seq;

	m5_pse_puts("\r\n==== [PSE] カーネル起動前 PSRAM init のトレース"
				"（UART0 直・Port C 複製・part5c）====\r\n");
	m5_pse_puts("[PSE] ここから先は sta_ker より前である"
				"（PS.INTLEVEL=15・単一コア・スケジューラ無し）\r\n");
	m5_pse_line("[PSE] prev_magic_ng(0=前回の記録が残っていた)=", (uint32_t) prev_ng);
	if (prev_ng == 0U) {
		m5_pse_line("[PSE] prev_stage(前回どこまで進んだか)=", prev_stage);
		m5_pse_line("[PSE]  prev_aux0=", prev_a0);
		m5_pse_line("[PSE]  prev_aux1=", prev_a1);
		m5_pse_line("[PSE]  prev_seq =", prev_seq);
		m5_pse_puts("[PSE] VERDICT pseprev=VALID\r\n");
	}
	else {
		m5_pse_line("[PSE]  magic0(実測)=", m5_pse.magic0);
		m5_pse_line("[PSE]  magic1(実測)=", m5_pse.magic1);
		m5_pse_puts("[PSE] VERDICT pseprev=NO_RECORD "
					"(前回の記録が残っていない＝初回起動か、リセットで SRAM が消えたか。"
					"どちらかはこれだけでは決まらない)\r\n");
	}

	/*  3. 新しい記録を始める（seq は 0 から）。 */
	m5_pse.seq     = 0U;
	m5_pse_active  = 1;
	m5_pse_step("enter m5_psram_early_init", M5_PSE_S_ENTER, 0U, 0U);

	/*  part5d: 「mmu_hal を IRAM へ移した」が本当に効いているかを**最初に**出す。
	 *  効いていないなら、この run の結果で仮説を判定してはいけない。 */
	m5_pse_report_hal_placement();

	/*  必ず先に呼ぶ。予約シンボル（_rodata_reserved_* / _instruction_reserved_*）は
	 *  ここで読まれ、我々の flash マッピングが「使用済み」として帳簿に載る。 */
	m5_pse_step("call esp_mmu_map_init", M5_PSE_S_MMUINIT, 0U, 0U);
	esp_mmu_map_init();
	m5_pse_step("esp_mmu_map_init returned", M5_PSE_S_MMUINIT_DONE, 0U, 0U);

	/*  part5c の対処: PSRAM を貼られる前に、我々の DROM/IROM を含む窓の先頭を予約する。 */
	m5_pse_step("reserve our flash window (part5c fix)", M5_PSE_S_RESERVE_OURS, 0U, 0U);
	m5_pse_reserve_our_flash_window();
	m5_pse_step("reserve done (a0=ok)", M5_PSE_S_RESERVE_OURS_DONE,
				(uint32_t) m5_pse_reserve_ok, 0U);

	if (m5_pse_reserve_ok == 0) {
		/*  予約できていないのに init を呼べば、run1 と同じ死に方をする。
		 *  「たぶん大丈夫」で進めない。カーネルは起動させ、報告はタスク文脈で行う。 */
		m5_psram_early_ran = 1;		/* 走ったことは事実（構成の誤りと区別する） */
		m5_psram_early_rc  = -1;
		m5_pse_puts("[PSE] 予約が成立していないので esp_psram_init() を**呼ばない**"
					"（rodata を壊さないため）\r\n");
		m5_pse_step("skipped esp_psram_init (reserve failed)", M5_PSE_S_END, 0U, 0U);
		m5_pse_active = 0;
		m5_pse_puts("==== [PSE] END ====\r\n");
		return;
	}

	m5_pse_step("call esp_psram_init", M5_PSE_S_PSINIT, 0U, 0U);
	rc = esp_psram_init();
	m5_pse_step("esp_psram_init returned (a0=rc)", M5_PSE_S_PSINIT_DONE, (uint32_t) rc, 0U);
	m5_psram_early_rc = rc;

	m5_psram_early_size   = (unsigned int) esp_psram_get_size();
	m5_psram_early_isinit = esp_psram_is_initialized();
	m5_pse_step("size/is_initialized read (a0=size a1=isinit)", M5_PSE_S_SIZE_DONE,
				(uint32_t) m5_psram_early_size, (uint32_t) m5_psram_early_isinit);

	m5_psram_early_ran = 1;
	m5_pse_step("leave m5_psram_early_init (kernel boot continues)", M5_PSE_S_END, 0U, 0U);

#if defined(M5_PSE_NC)
	/*
	 *  ============================================================================
	 *  negative control（`-DA1_M5_PSE_NC=ON` のときだけ入る・既定 OFF）
	 *  ============================================================================
	 *  `psearly` の判定が **always-pass ではない**ことを、実機で 1 回の焼きで
	 *  実演するためのスイッチである。
	 *  やることは 1 つだけ: **END を刻んだ後に `.diag_noinit` の `seq` を 1 だけ進める**。
	 *  ⇒ 段は END のまま／マジックも有効／記録も生きている——**seq だけが違う**。
	 *  ⇒ 正しく実装されていれば `psearly=FAIL_SEQ_MISMATCH` になる**はず**である。
	 *  これが PASS のままなら、判定器の比較が壊れている（＝以後この判定を信じない）。
	 *
	 *  1 因子であること: 他の VERDICT（`pseleave`/`psraminit`/`psramrw` 等）は
	 *  1 つも変えない。`M5_PSE_NC` は `A1_M5_PSRAM=ON` のときしか定義されないので
	 *  golden 6 構成には届かない（CMakeLists.txt のガードで FATAL）。
	 */
	m5_pse.seq++;
	m5_pse_puts("[PSE] NEGATIVE CONTROL 有効(M5_PSE_NC): END の後に seq を"
				"意図的に 1 進めた。psearly は FAIL_SEQ_MISMATCH になるはずである\r\n");
#endif /* defined(M5_PSE_NC) */

	/*
	 *  part5i: **PS.INTLEVEL を持ち帰れたか**の検査（検出するだけ・直さない）
	 *
	 *  【なぜ要るか】part5h の実機実測で、`esp_psram_impl_enable()` の中の
	 *  `esp_gpio_reserve()` → `__atomic_fetch_or_8()` → `unl_cpu()` が
	 *  **PS.INTLEVEL を 15 → 0 へ落として帰る**ことが確定した。
	 *  ⇒ 我々は `INTLEVEL=15` の文脈（`software_init_hook`）で IDF を呼んでいるのだから、
	 *    **帰ってきたときに 15 のままであることは「契約」である**。
	 *
	 *  【なぜ「戻す」ではなく「検出する」だけにしたか】
	 *  ここで `rsil 15` を打てば症状は消えるが、**原因（`__atomic_fetch_*_8` の
	 *  ロック解除 API 誤用）が直ったかどうかが実測で見えなくなる**。
	 *  ⇒ 対処は根治側（`m5_kernel_shim.c` の SIL 化）で行い、ここは
	 *    **その効果を測る計器**として置く。「症状を消す」と「原因を直す」を混ぜない。
	 *  将来この検査が FAIL に戻ったら、**新しい経路が同じ型の欠陥を持ち込んだ**ということ。
	 *
	 *  part5j: この検査は**恒久的に残す**（part5i §6-4・§7-2 の明示的な指示）。
	 *  撤去したのは「死点を二分するパン屑（BC1〜BC9）」であって、
	 *  **invariant が破れたら叫ぶ計器**ではない。この 2 つを混ぜないこと。
	 */
	{
		uint32_t	ps = m5_pse_rsr_ps_raw();

		m5_pse_line("[PSE] 退出時 PS=", ps);
		if ((ps & 0x0000000FU) == 0x0FU) {
			m5_pse_puts("[PSE] VERDICT pseleave=PASS_INTLEVEL_15 "
						"(カーネル起動前の割込み全マスクを保ったまま帰れた)\r\n");
		}
		else {
			m5_pse_puts("[PSE] VERDICT pseleave=FAIL_INTLEVEL_LOST "
						"(早期 init の中で PS.INTLEVEL が壊された＝"
						"呼んだ IDF/シムのどこかが『保存/復元』ではなく"
						"『ロック解除』をしている)\r\n");
		}
	}

	m5_pse_active = 0;
	m5_pse_puts("==== [PSE] END ====\r\n");
}

/*
 *  ============================================================================
 *  part5j（2026-07-28）— **計装の撤去と、そのあとに残す「計器」**
 *  ============================================================================
 *
 *  【何を撤去したか】part5e〜part5g で死点を二分するために置いたパン屑
 *  **BC1〜BC9（BC5B/BC5C を含む 11 本）**をすべて撤去した。呼出し側も同時に消した:
 *      `fmp3/arch/xtensa_gcc/common/start.S`（BC2）／`core_support.S`（BC9）／
 *      `core_kernel_impl.c`（BC4・BC5・BC5C）／
 *      `fmp3/target/esp32s3_devkitc_gcc/target_kernel_impl.c`（BC1・BC3）／
 *      `diag_recorder.c`（BC6）／`chip_serial_sio.c`（BC7）
 *  ⇒ 共通 arch の 3 ファイル（`start.S`・`core_support.S`・`target_kernel_impl.c`）と
 *    `diag_recorder.c`・`chip_serial_sio.c` から `M5_PSRAM` の判別子が**完全に消えた**。
 *
 *  【なぜ撤去してよいか】part5h で死点が 1 命令（`enable_int(5)` の `wsr.intenable`）まで
 *  落ち、真因（`m5_kernel_shim.c` の `__atomic_fetch_*_8` が `unl_cpu()` を呼んで
 *  `PS.INTLEVEL` を 15→0 に落とす）が逆アセンブルで特定され、その根治が part5i で
 *  **実機 6/6** で検証された。**二分探索の点は役目を終えた**（残しても情報を増やさない）。
 *
 *  【何を残したか — 残す理由は「二分」ではなく「invariant」である】
 *  part5h/part5i で明文化された invariant はこれである（part5i §6-4）:
 *
 *      **`config_int` が INTENABLE へ INT6 を立ててから `target_hrt_initialize` が
 *        Level-1 入口（`xtos_exc_handler_table[4]`）を張るまでの全区間で、
 *        `PS.INTLEVEL` は 15 でなければならない。**
 *
 *  この区間の状態は「保留中の tick(INT6) があり／CCOMPARE0 は未設定で／Level-1 入口は
 *  ROM 既定のまま」である。INTLEVEL が 15 でなくなった瞬間に**無音で止まる**
 *  （part5h が実際にそうなった）。この invariant はこれまで**暗黙**で、
 *  破れても誰も気づかなかった。
 *
 *  ⇒ **「直す」のではなく「破れたら叫ぶ」**（part5i §6-4）。残す計器は 3 つ:
 *      (1) `pseleave`   … 早期 init から**戻った時点**（`m5_psram_early_init` 末尾）
 *      (2) `pseintlevel` / `psel1vec` / `psepend`
 *                       … `config_int` の `wsr.intenable` **直前**＝区間の**入口**
 *      (3) `psehrt`     … `target_hrt_initialize` の**入口**＝区間の**出口**
 *  (1) は part5i が「恒久的に残す」と明記したもの。(2)(3) はその区間の両端であり、
 *  **「戻す」対処を 1 行も入れていない**——入れると根治が効かなくても PASS するので、
 *  計器としての意味が消える（part5i §5 の (a) を採らなかったのと同じ理由）。
 *
 *  【ゲートを `M5_PSRAM` に限った理由（広げなかったことの根拠を書く）】
 *  この危険は PSRAM 固有ではない——非 PSRAM の m5 既定でも `config_int` は
 *  CCOMPARE0 未設定のまま INT6 を許可している（`CORE_INTENABLE_INIT = 1U<<6`）。
 *  それでも `M5_PSRAM` に限ったのは次の 3 点による:
 *    (a) 計器の実体はこの TU（`m5/shim/m5_psram.c`）にあり、**m5 バリアントでしか
 *        コンパイルされない**。ゲートだけ広げると s3-smp/lx6 で未定義参照になる。
 *    (b) ゲートを広げれば golden 6 構成のバイトが動く。「叫ぶだけ」の計器のために
 *        golden 6 本を作り直す価値は無い（撤去作業の主目的が golden 不変である）。
 *    (c) invariant を**実際に破った実装**（IDF の `esp_gpio_reserve()` →
 *        64bit アトミック → `unl_cpu()`）は **PSRAM 構成でしか通らない**ことが
 *        実測で確定している（part5h §7「限界2 は解消した」）。⇒ 露出は PSRAM に閉じる。
 *  **限界（申し送り）**: 将来 m5 以外が早期段で IDF を呼ぶようになったら、この計器は
 *  届かない。そのときは計器の実体を `m5/shim/` の外へ移し、独立した opt-in
 *  （既定 OFF・`M5_PSRAM` とは別）で広げること。**今は移さない**——移すと
 *  golden 6 構成の TU 構成が変わるからである（判断を先送りする理由を明示しておく）。
 *
 *  【stage は刻まない（これが最重要）】この 3 計器は `m5_pse_puts()` 系だけを使い、
 *  `m5_pse_mark()`／`m5_pse_step()` を**呼ばない**。`psearly` の前提
 *  「`M5_PSE_S_END` の後は誰も stage を刻まない」を守るためである。
 *  BC1〜BC9 はこの前提を壊し、`psearly=FAIL_STAGE_MISMATCH` を招いた（part5i §1）。
 */
#define M5_PSE_XT_EXCCAUSE_L1	4U		/* target_timer.h:86 XT_EXCCAUSE_LEVEL1_INTERRUPT */

/*
 *  ESP32-S3 で **Level-1** であることが分かっている CPU 割込み番号のビット。
 *  本構成が `config_int` で触るのは `_kernel_intinib_table = {5,4,8,9,12}`（実測）と、
 *  `CORE_INTENABLE_INIT` が seed する INT6（tick/CCOMPARE0）だけである。
 *  **この集合の外のビットが絡んだら「飛ぶかどうか」を我々は判定できない**ので、
 *  断定せず `INCONCLUSIVE` を出す（判定器が知らないことを断定しないための保険）。
 */
#define M5_PSE_L1_KNOWN		((1U << 4) | (1U << 5) | (1U << 6) \
							 | (1U << 8) | (1U << 9) | (1U << 12))

extern void			_kernel_l1int_entry(void);	/* core_support.S（実測 T シンボル） */
extern void			*xtos_exc_handler_table[];	/* ROM のデータ（実測 A シンボル）    */

static uint32_t
m5_pse_rsr_interrupt(void)
{
	uint32_t	v;

	Asm("rsr.interrupt %0" : "=a"(v));
	return(v);
}

static uint32_t
m5_pse_rsr_ccount(void)
{
	uint32_t	v;

	Asm("rsr.ccount %0" : "=a"(v));
	return(v);
}

static uint32_t
m5_pse_rsr_ccompare0(void)
{
	uint32_t	v;

	Asm("rsr.ccompare0 %0" : "=a"(v));
	return(v);
}

/*  " key=0x........"（改行なし）。1 行に状態を詰めて出すため。 */
static void
m5_pse_kv(const char *key, uint32_t v)
{
	m5_pse_puts(" ");
	m5_pse_puts(key);
	m5_pse_puts("=");
	m5_pse_hex(v);
}

/*
 *  ============================================================================
 *  計器 (2) — `config_int` の `wsr.intenable` **直前**（invariant 区間の入口）
 *  ============================================================================
 *  `core_kernel_impl.c: config_int()` から**毎回**呼ばれる（本構成は 5 回）。
 *  **読むだけ・1 ビットも書かない。**対処もしない（叫ぶだけ）。
 *
 *  【出す 3 つの判定】
 *    `pseintlevel` … invariant そのもの（PS.INTLEVEL == 15 か）
 *    `psel1vec`    … Level-1 入口が我々のものか ROM 既定か（`psepend` の共変数）
 *    `psepend`     … **保留中の割込みが、この書込みで実際に飛ぶか**
 *
 *  【`psepend` の文言を part5j で作り直した理由（part5i §2-2 の指摘）】
 *  旧実装は `pending & willwrite != 0` だけで
 *      「`wsr.intenable` の瞬間に飛ぶ」
 *  と**断定**していた。しかし Xtensa の受理条件は
 *      「`INTERRUPT & INTENABLE` のビットが立ち、**かつ その割込みのレベル >
 *        PS.INTLEVEL**」
 *  であり、**飛ぶかどうかは `PS.INTLEVEL` に依存する**。実際 part5i の run は
 *  `INTLEVEL=15`（＝飛ばない）のに `FAIL_PENDING_WILL_FIRE` を出しており、
 *  **判定行を単独で読むと誤った結論になる**状態だった。
 *  ⇒ 新実装は **INTLEVEL と Level-1 入口を判定の中に取り込み**、
 *    「保留がある」と「飛ぶ」と「受け手が居ない」を**別の値に分ける**。
 *  これで `psepend` は**単独で読める**（`pseintlevel` を併読しなくても誤らない）。
 *
 *  【always-pass でないことの根拠】part5h の実測値
 *  （`ilv=0` / `pend&willwr=0x40` / `l1vec=0x40034eb8 != _kernel_l1int_entry`）を
 *  この述語に入れると **`FAIL_PENDING_FIRES_NO_HANDLER`** になる。
 *  part5i の実測値（`ilv=15`・他同じ）だと `PASS_PENDING_MASKED_BY_INTLEVEL` になる。
 *  ⇒ **同じ入力の 1 因子（INTLEVEL）だけで PASS と FAIL が分かれる**＝生きている。
 */
static unsigned int	m5_pse_intchk_n;	/* config_int の呼出し回数（.bss） */

void	m5_psram_intcheck(unsigned int intno, unsigned int softmask, unsigned int vpri);
void
m5_psram_intcheck(unsigned int intno, unsigned int softmask, unsigned int vpri)
{
	uint32_t	ps     = m5_pse_rsr_ps_raw();
	uint32_t	ilv    = ps & 0x0000000FU;
	uint32_t	pend   = m5_pse_rsr_interrupt();
	uint32_t	willwr = (softmask | (1U << intno)) & vpri;
	uint32_t	hit    = pend & willwr;
	uint32_t	l1vec  = (uint32_t)(uintptr_t) xtos_exc_handler_table[M5_PSE_XT_EXCCAUSE_L1];
	uint32_t	ours   = (uint32_t)(uintptr_t) &_kernel_l1int_entry;

	m5_pse_intchk_n++;

	/*  状態は 1 行に詰める（撤去前は 15 行×5＝75 行あった）。 */
	m5_pse_puts("[PSE] intchk");
	m5_pse_kv("n", (uint32_t) m5_pse_intchk_n);
	m5_pse_kv("intno", intno);
	m5_pse_kv("ilv", ilv);
	m5_pse_kv("ie_now", m5_pse_rsr_intenable_raw());
	m5_pse_kv("ie_will", willwr);
	m5_pse_kv("pend", pend);
	m5_pse_kv("hit", hit);
	m5_pse_kv("ccount", m5_pse_rsr_ccount());
	m5_pse_kv("ccompare0", m5_pse_rsr_ccompare0());
	m5_pse_kv("l1vec", l1vec);
	m5_pse_kv("ours", ours);
	m5_pse_putc('\r');
	m5_pse_putc('\n');

	/*  --- (i) invariant そのもの --- */
	if (ilv == 0x0FU) {
		m5_pse_puts("[PSE] VERDICT pseintlevel=PASS_15 "
					"(invariant 成立: INT6 を許可する時点で割込みは全マスク)\r\n");
	}
	else {
		m5_pse_puts("[PSE] VERDICT pseintlevel=FAIL_NOT_15 "
					"(invariant が破れた: config_int の時点で PS.INTLEVEL が 15 でない。"
					"どこかが『保存/復元』ではなく『ロック解除』をしている"
					"——part5h の死因と同じ型である)\r\n");
	}

	/*  --- (ii) Level-1 入口（psepend の共変数） --- */
	if (l1vec == ours) {
		m5_pse_puts("[PSE] VERDICT psel1vec=INSTALLED "
					"(我々の _kernel_l1int_entry が入っている)\r\n");
	}
	else {
		m5_pse_puts("[PSE] VERDICT psel1vec=NOT_INSTALLED "
					"(Level-1 の入口はまだ ROM 既定＝target_hrt_initialize 未実行。"
					"この時点では設計どおりであり、それ自体は異常ではない)\r\n");
	}

	/*  --- (iii) 保留と発火の判定（INTLEVEL を判定の中に入れてある） --- */
	if (hit == 0U) {
		m5_pse_puts("[PSE] VERDICT psepend=PASS_NO_PENDING "
					"(これから許可するビットに保留は無い)\r\n");
	}
	else if ((hit & ~((uint32_t) M5_PSE_L1_KNOWN)) != 0U) {
		m5_pse_puts("[PSE] VERDICT psepend=INCONCLUSIVE_UNKNOWN_LEVEL "
					"(保留ビットに、割込みレベルを我々が知らない番号が混じっている。"
					"レベルが分からなければ『飛ぶ』かどうかは決められない——断定しない)\r\n");
	}
	else if (ilv >= 1U) {
		m5_pse_puts("[PSE] VERDICT psepend=PASS_PENDING_MASKED_BY_INTLEVEL "
					"(保留中の割込みはあるが、対象は全て Level-1 で PS.INTLEVEL>=1 が"
					"塞ぐので**飛ばない**＝設計どおり。『保留がある』こと自体は異常ではない)\r\n");
	}
	else if (l1vec != ours) {
		m5_pse_puts("[PSE] VERDICT psepend=FAIL_PENDING_FIRES_NO_HANDLER "
					"(保留中の Level-1 割込みがあり、PS.INTLEVEL=0 なので"
					"**この wsr.intenable で実際に飛ぶ**。しかも Level-1 入口は ROM 既定＝"
					"**受け手が居ない**。part5h の無音ハングの機序そのもの)\r\n");
	}
	else {
		m5_pse_puts("[PSE] VERDICT psepend=WARN_PENDING_FIRES_HANDLER_OK "
					"(保留中の Level-1 割込みがあり PS.INTLEVEL=0 なので飛ぶ。"
					"入口は我々のものなので即死はしないが、カーネル初期化中の発火は"
					"想定外である)\r\n");
	}
}

/*
 *  ============================================================================
 *  計器 (3) — `target_hrt_initialize` の**入口**（invariant 区間の出口）
 *  ============================================================================
 *  `target_timer.c: target_hrt_initialize()` の先頭から呼ばれる。この関数が
 *  `xtos_exc_handler_table[4]` へ `_kernel_l1int_entry` を書く（`target_timer.c:367`）ので、
 *  **危険な窓（受け手が居ないまま Level-1 が飛びうる窓）はここで閉じる**。
 *  ⇒ 入口で `PS.INTLEVEL == 15` を確かめれば、
 *    「`config_int` から `target_hrt_initialize` までの間に INTLEVEL が落ちなかったか」が
 *    **反証可能**になる。計器 (2) が区間の入口、これが出口である。
 *
 *  【なぜ `start_dispatch`（`core_support.S`）ではなくここか】
 *   ・危険な窓が閉じるのは `start_dispatch` ではなく**この関数**である
 *     （l1vec を張るのがここ・CCOMPARE0 を張るのは直後の `set_hrt_event`）。
 *     ⇒ 窓の出口として意味論的に正しいのはこちらである。
 *   ・`start_dispatch` に置くと**共通 arch のアセンブラ（ディスパッチャ）に
 *     診断コードを恒久的に残す**ことになる。BC9 の `callx8` がまさにそれで、
 *     撤去の主目的（共通 arch を綺麗にする）に反する。
 *   ・`set_hrt_event` 直前（part5i の提案）は submodule `fmp3_core` の中で、
 *     我々の側に挟める点が無い（`target_hrt_set_event` は `Inline` で、しかも
 *     以後 tick ごとに呼ばれるので恒久計器には向かない）。
 *  ⇒ **入口 1 点＋出口 1 点で区間を挟む**のが、コストと意味論の両方で最良と判断した。
 *
 *  **読むだけ・書かない・直さない。**
 */
void	m5_psram_hrtcheck(void);
void
m5_psram_hrtcheck(void)
{
	uint32_t	ps  = m5_pse_rsr_ps_raw();
	uint32_t	ilv = ps & 0x0000000FU;

	m5_pse_puts("[PSE] hrtchk");
	m5_pse_kv("ps", ps);
	m5_pse_kv("ilv", ilv);
	m5_pse_kv("ie", m5_pse_rsr_intenable_raw());
	m5_pse_kv("ccompare0", m5_pse_rsr_ccompare0());
	m5_pse_putc('\r');
	m5_pse_putc('\n');

	if (ilv == 0x0FU) {
		m5_pse_puts("[PSE] VERDICT psehrt=PASS_INTLEVEL_15 "
					"(invariant 成立: config_int が INT6 を立ててから Level-1 入口を"
					"張るまで、INTLEVEL は 15 のままだった)\r\n");
	}
	else {
		m5_pse_puts("[PSE] VERDICT psehrt=FAIL_INTLEVEL_LOST "
					"(invariant が破れた: config_int と target_hrt_initialize の間で"
					"PS.INTLEVEL が 15 でなくなった。受け手の居ない Level-1 割込みが"
					"飛びうる窓が開いている)\r\n");
	}
}

/*
 *  ============================================================================
 *  タスク文脈から「今回の起動の」パン屑を読む（機構そのものの検査）
 *  ============================================================================
 *  【何を検査しているのか（part5j で言い直した）】
 *  **`.diag_noinit` の記録が、早期 init を抜けた後（カーネル初期化〜`main_task`）に
 *    誰にも壊されていないこと**——それだけである。
 *  これは「`.diag_noinit` がリセットを跨いで保持されるか」とは**別の検査**である
 *  （そちらは `pseprev` の担当で、part5b から一度も PASS していない）。
 *  part5i §3 で私（＝前任）はこの 2 つを取り違えて予測を外している。混同しないこと。
 *
 *  【part5i で FAIL していた理由と、その直し方】
 *  旧実装は「最終段は `M5_PSE_S_END` のはず」という**定数の期待値**を持っていた。
 *  BC1〜BC9 が END の後にも stage を刻んだため前提が陳腐化し、
 *  `FAIL_STAGE_MISMATCH` が出た（記録は壊れていなかった。part5i §1 が
 *  `seq=49` の算術で実証）。
 *  ⇒ part5j で (i) **END 以降に stage を刻む計装を撤去し**、
 *    (ii) さらに **期待値を定数で持つのをやめた**（`m5_pse_expect_seq` は END を
 *    刻んだ瞬間に**実行時に採る**）。定数が無いので二度と陳腐化しない。
 *
 *  【always-pass でないことの根拠（3 つの独立な FAIL 経路が実在する）】
 *    ・`magic` が合わない            → `INCONCLUSIVE_NO_RECORD`
 *    ・END を刻んでいないのに到達    → `FAIL_NO_SNAPSHOT`
 *    ・最終段が END でない           → `FAIL_STAGE_MISMATCH`（part5i で**実際に出た**）
 *    ・seq が END 時点から動いている  → `FAIL_SEQ_MISMATCH`
 *  特に `FAIL_STAGE_MISMATCH` は **実機で発火した実績がある**（part5i の run2/run3）。
 *  `FAIL_SEQ_MISMATCH` は `M5_PSE_NC`（`-DA1_M5_PSE_NC=ON`）で**意図的に発火させられる**
 *  ＝negative control。「壊したら落ちる」ことを実演できない判定は判定ではない。
 *
 *  【控えを `.bss` に置く理由】記録は `.diag_noinit`（NOLOAD・BSS クリア範囲の外）、
 *  控えは `.bss`。**記憶域が別だからこそ差が出る**。同じ領域に置いたら、
 *  その領域が壊れたとき控えも一緒に壊れて検出できない。
 */
static void
m5_pse_report(void)
{
	unsigned int	ng    = m5_pse_check();
	uint32_t		stage = m5_pse_stage();

	m5_log_now("==== [PSE] パン屑（.diag_noinit）の読み出し ====");
	m5_log_now_u32("[PSE] magic_ng(0=有効)=", (unsigned int) ng);
	m5_log_now_u32("[PSE] last_stage=", (unsigned int) stage);
	m5_log_now_u32("[PSE] aux0=", (unsigned int) m5_pse.aux0);
	m5_log_now_u32("[PSE] aux1=", (unsigned int) m5_pse.aux1);
	m5_log_now_u32("[PSE] seq =", (unsigned int) m5_pse.seq);
	m5_log_now_u32("[PSE] expect_seq(END 時点の控え・.bss)=",
				   (unsigned int) m5_pse_expect_seq);
	m5_log_now_u32("[PSE] expect_valid=", (unsigned int) m5_pse_expect_valid);
	if (ng != 0U) {
		m5_log_now("[PSE] VERDICT psearly=INCONCLUSIVE_NO_RECORD "
				   "(タスク文脈まで来たのにマジックが合わない＝**記録機構が壊れている**。"
				   "この機構の出力を根拠にしてはならない)");
	}
	else if (m5_pse_expect_valid == 0) {
		m5_log_now("[PSE] VERDICT psearly=FAIL_NO_SNAPSHOT "
				   "(有効な記録が在るのに、この起動では END を一度も刻んでいない＝"
				   "早期 init が END まで行かなかったか、記録が**前回起動の残骸**である。"
				   "どちらにせよ今回の記録として読んではならない)");
	}
	else if (stage != M5_PSE_S_END) {
		m5_log_now("[PSE] VERDICT psearly=FAIL_STAGE_MISMATCH "
				   "(最終段が END でない＝**END の後に誰かが stage を刻んだ**か、"
				   "記録が壊された。part5i ではこれが前者（BC1〜BC9 の計装）で出た。"
				   "END より後に m5_pse_mark()/m5_pse_step() を呼ぶ計装を足さないこと)");
	}
	else if (m5_pse.seq != m5_pse_expect_seq) {
		m5_log_now("[PSE] VERDICT psearly=FAIL_SEQ_MISMATCH "
				   "(段は END のままなのに seq が END 時点の控えから動いている＝"
				   "早期 init を抜けた後に .diag_noinit が書き換えられている。"
				   "段だけ見ていたら見逃す型の破壊である)");
	}
	else {
		m5_log_now("[PSE] VERDICT psearly=PASS_END_REACHED "
				   "(早期 init は最後まで通り、記録は段も seq も END 時点のまま"
				   "タスク文脈まで生き残っている＝**boot 内で不可侵だった**。"
				   "『リセットを跨いで保持される』は別の話＝pseprev を見ること)");
	}
}

/*
 *  ============================================================================
 *  段階2b-2: **PSRAM のキャッシュ整合を数値で判定する**（`pscache`）
 *  ============================================================================
 *  【何を確かめるのか】設計 §2-6 の未知 1:
 *    「S3 に HW キャッシュコヒーレンシは無い。CPU が PSRAM へ書いた内容は
 *      **ダーティなキャッシュ行に留まり**、DMA（LGFX の pushImage）は
 *      PSRAM 上の**古いデータ**を読む」
 *  これは IDF の docs（mm.rst:160-166）とソースから導いた**推測**であって、
 *  **この板で実測したことは一度も無い**。⇒ ここで実測する。
 *
 *  【なぜ LCD を使わないのか — 判定設計】
 *  本来の症状は「表示が壊れる」だが、**目視は run ごとにブレて GATE に使えない**
 *  （目標 README §3 の教訓。LCD は `readRect` が構造的に不可能で読み戻せない）。
 *  ⇒ **同じ機構を、LCD を介さずに数値で測る。**
 *    キャッシュに書いた内容が「PSRAM まで届いているか」は、
 *    **invalidate（＝ダーティ行を書き戻さずに捨てる）してから読み返せば分かる**。
 *      ・書き戻していなければ → 捨てられて **古い値** が読める
 *      ・書き戻していれば     → **新しい値** が読める
 *  これは DMA が見る景色と**同じもの**を見ている（どちらも「PSRAM の実体」）。
 *
 *  【always-pass でないことの根拠 — 対照が同一 run に内蔵されている】
 *  ケース A（writeback しない）と ケース B（writeback する）を**同じ run で両方**走らせ、
 *    **A では古い値・B では新しい値**が読めることを要求する。
 *  A が「新しい値」を返したら、それは
 *    「この板にはコヒーレンシがある（＝未知 1 が誤り）」という**新事実**であり、
 *    そのときは判定を PASS にせず **INCONCLUSIVE として停止**する（勝手に喜ばない）。
 *  B が「古い値」を返したら writeback が効いていない＝**本当の欠陥**。
 *
 *  【事前に「古い値」を作り込む】
 *  A で「たまたま PSRAM に P が入っていた」false PASS を防ぐため、
 *    **先に Q を書いて writeback し、PSRAM が確実に Q であることを作ってから** P を書く。
 *    ⇒ 期待値は「P と違う」ではなく **「ちょうど Q」**という強い主張になる。
 *
 *  **書く先は PSRAM の末尾側**（我々の他の用途と重ならない場所）。
 *  番地は `m5_psram_window()` から取る＝**焼き込まない**。
 */
#define M5_PSC_LEN		1024U		/* キャッシュ行(32B)の倍数・十分大きい */
#define M5_PSC_PAT_Q	0x5A5A5A5AU	/* 「古い値」 */
#define M5_PSC_PAT_P	0xA5A5A5A5U	/* 「新しい値」 */

extern bool_t	cache_hal_writeback_addr(uint32_t vaddr, uint32_t size);
extern bool_t	cache_hal_invalidate_addr(uint32_t vaddr, uint32_t size);

/*  領域を pat で埋める（volatile で最適化除去を防ぐ）。 */
static void
m5_psc_fill(uint32_t base, uint32_t pat)
{
	volatile uint32_t	*p = (volatile uint32_t *)(uintptr_t) base;
	uint32_t			i;

	for (i = 0U; i < (M5_PSC_LEN / 4U); i++) {
		p[i] = pat;
	}
}

/*  pat と違う語の数を数える。 */
static uint32_t
m5_psc_count_ne(uint32_t base, uint32_t pat)
{
	volatile uint32_t	*p = (volatile uint32_t *)(uintptr_t) base;
	uint32_t			i, n = 0U;

	for (i = 0U; i < (M5_PSC_LEN / 4U); i++) {
		if (p[i] != pat) { n++; }
	}
	return(n);
}

static void
m5_psram_cache_check(void)
{
	uint32_t	base = 0U, len = 0U;
	uint32_t	tgt;
	uint32_t	ne_q_after_a, ne_p_after_a;
	uint32_t	ne_p_after_b;

	m5_log_now("==== [PSC] PSRAM のキャッシュ整合（未知1の実測）====");

	if (m5_psram_window(&base, &len) == 0) {
		m5_log_now("[PSC] VERDICT pscache=INCONCLUSIVE_NO_WINDOW "
				   "(PSRAM が map されていない＝この試験は成立しない)");
		return;
	}
	m5_log_now_u32("[PSC] 窓の先頭=", (unsigned int) base);
	m5_log_now_u32("[PSC] 窓の長さ=", (unsigned int) len);

	if (len < (M5_PSC_LEN * 2U)) {
		m5_log_now("[PSC] VERDICT pscache=INCONCLUSIVE_WINDOW_TOO_SMALL "
				   "(窓が試験領域より小さい)");
		return;
	}
	/*  末尾から 1 ページぶん内側を使う（他の用途と重ねない）。 */
	tgt = base + len - 0x10000U;
	m5_log_now_u32("[PSC] 試験に使う番地=", (unsigned int) tgt);

	/*  ---- 下ごしらえ: PSRAM の実体を確実に Q にする ---- */
	m5_psc_fill(tgt, M5_PSC_PAT_Q);
	(void) cache_hal_writeback_addr(tgt, M5_PSC_LEN);
	(void) cache_hal_invalidate_addr(tgt, M5_PSC_LEN);
	if (m5_psc_count_ne(tgt, M5_PSC_PAT_Q) != 0U) {
		m5_log_now("[PSC] VERDICT pscache=INCONCLUSIVE_SETUP_FAILED "
				   "(下ごしらえ（Q を書き戻して読み返す）が通らない＝"
				   "PSRAM か cache_hal が期待どおり動いていない。試験の不成立)");
		return;
	}

	/*  ---- ケース A: writeback **しない**で invalidate ---- */
	m5_psc_fill(tgt, M5_PSC_PAT_P);			/* ダーティ行に P が載る */
	(void) cache_hal_invalidate_addr(tgt, M5_PSC_LEN);	/* 書き戻さずに捨てる */
	ne_q_after_a = m5_psc_count_ne(tgt, M5_PSC_PAT_Q);
	ne_p_after_a = m5_psc_count_ne(tgt, M5_PSC_PAT_P);
	m5_log_now_u32("[PSC] A(writeback無): Q と違う語数=", (unsigned int) ne_q_after_a);
	m5_log_now_u32("[PSC] A(writeback無): P と違う語数=", (unsigned int) ne_p_after_a);

	/*  ---- ケース B: writeback **してから** invalidate ---- */
	m5_psc_fill(tgt, M5_PSC_PAT_P);
	(void) cache_hal_writeback_addr(tgt, M5_PSC_LEN);	/* これが対処そのもの */
	(void) cache_hal_invalidate_addr(tgt, M5_PSC_LEN);
	ne_p_after_b = m5_psc_count_ne(tgt, M5_PSC_PAT_P);
	m5_log_now_u32("[PSC] B(writeback有): P と違う語数=", (unsigned int) ne_p_after_b);

	/*  ---- 判定 ---- */
	if (ne_p_after_b != 0U) {
		m5_log_now("[PSC] VERDICT pscache=FAIL_WRITEBACK_INEFFECTIVE "
				   "(writeback したのに PSRAM へ届いていない＝**対処が効いていない**。"
				   "この状態では frame_buf を PSRAM へ出してはならない)");
		return;
	}
	if ((ne_q_after_a == 0U) && (ne_p_after_a != 0U)) {
		m5_log_now("[PSC] VERDICT pscache=PASS_WRITEBACK_REQUIRED "
				   "(未知1が**実測で確認された**: writeback 無しでは CPU の書込みが"
				   "キャッシュに留まり PSRAM へ届かない（A で古い値 Q が読めた）。"
				   "writeback すれば届く（B）。⇒ **LGFX へ渡す前に writeback が必要**)");
		return;
	}
	if (ne_p_after_a == 0U) {
		m5_log_now("[PSC] VERDICT pscache=INCONCLUSIVE_COHERENT "
				   "(A（writeback 無し）でも新しい値が読めた＝"
				   "**この経路にはコヒーレンシがあるように見える**。これは未知1の"
				   "前提を覆す**新事実**である。喜んで PASS にしてはならない——"
				   "invalidate が効いていないだけかもしれない。停止して調べること)");
		return;
	}
	m5_log_now("[PSC] VERDICT pscache=INCONCLUSIVE_UNEXPECTED "
			   "(A の読み値が Q でも P でもない＝想定外。値は上のログ。"
			   "分からないものを PASS にしない)");
}

void	m5_psram_probe(void);
void
m5_psram_probe(void)
{
	size_t	sz = 0U;

	m5_log_now("==== [PSRAM] 8MB quad PSRAM（初期化はカーネル起動前に済んでいる） ====");
	m5_log_now("[PSRAM] 注意: PSRAM の窓 0x3C000000-0x3E000000 の中に DROM(0x3C100000) が居る。"
			   "マッピングを誤れば rodata が壊れて即死する");

	/*  先にパン屑機構そのものを検証する（part5c）。 */
	m5_pse_report();

	/*
	 *  ここでは **init を一切やり直さない**。`m5_psram_early_init()`
	 *  （software_init_hook＝カーネル起動前）が済ませている。
	 *  `loc_cpu()` も使わない——止める相手（init 中のクロック変更）がもう居ない。
	 *  この関数がやるのは「早期 init の結果の報告」と「全域 RW の確認」だけである。
	 */
	m5_log_now_u32("[PSRAM] 早期 init は走ったか（1=走った）=", (unsigned int) m5_psram_early_ran);
	m5_log_now_u32("[PSRAM] 早期 init の esp_psram_init() 戻り値（0=ESP_OK）=",
				   (unsigned int) m5_psram_early_rc);
	m5_log_now_u32("[PSRAM] 早期 init 直後の esp_psram_get_size()（バイト）=",
				   m5_psram_early_size);
	m5_log_now_u32("[PSRAM] 早期 init 直後の esp_psram_is_initialized()=",
				   (unsigned int) m5_psram_early_isinit);

	if (m5_psram_early_ran == 0) {
		m5_log_now("[PSRAM] VERDICT psraminit=FAIL_PREINIT_NOT_CALLED "
				   "(カーネル起動前の m5_psram_early_init() が走っていない＝"
				   "software_init_hook からの呼出しが届いていない。構成の誤りであって"
				   "PSRAM の話ではない)");
		m5_log_now("[PSRAM] VERDICT psramrw=INCONCLUSIVE_NO_INIT "
				   "(初期化が通っていないので読み書きは問えない。試験の不成立)");
		m5_log_now("==== [PSRAM] END ====");
		return;
	}

	if (m5_psram_early_rc != 0) {
		m5_log_now("[PSRAM] VERDICT psraminit=FAIL_INIT "
				   "(初期化が通らなかった。チップが応答しないのか、番地の割当てに"
				   "失敗したのかは戻り値と直前の IDF ログで分ける)");
		m5_log_now("[PSRAM] VERDICT psramrw=INCONCLUSIVE_NO_INIT "
				   "(初期化が通っていないので読み書きは問えない。試験の不成立)");
		m5_log_now("==== [PSRAM] END ====");
		return;
	}

	/*
	 *  これが「BSS クリアで帳簿が消えていないか」の検出器である。
	 *  早期 init が ESP_OK だったのに、タスク文脈まで来た時点で
	 *  `esp_psram_is_initialized()` が偽なら、**間に .bss を消した何かが居る**。
	 *  呼ぶ位置を誤ると必ずここに落ちる＝仮説が反証可能になっている。
	 */
	if (esp_psram_is_initialized() == 0) {
		m5_log_now("[PSRAM] VERDICT psraminit=FAIL_STATE_LOST "
				   "(早期 init は ESP_OK だったのに、タスク文脈では未初期化に見える＝"
				   "**間に .bss(s_psram_ctx/s_mmu_ctx) が消されている**。"
				   "呼出し位置が BSS クリアより前だとこうなる)");
		m5_log_now("[PSRAM] VERDICT psramrw=INCONCLUSIVE_NO_INIT "
				   "(帳簿が失われているので読み書きは問えない。試験の不成立)");
		m5_log_now("==== [PSRAM] END ====");
		return;
	}

	sz = esp_psram_get_size();
	m5_log_now_u32("[PSRAM] esp_psram_get_size()（バイト）=", (unsigned int) sz);
	m5_log_now_u32("[PSRAM]   MB 換算=", (unsigned int)(sz >> 20));
	m5_log_now_u32("[PSRAM]   esp_psram_is_initialized()=",
				   (unsigned int) esp_psram_is_initialized());

	if (sz == (8U * 1024U * 1024U)) {
		m5_log_now("[PSRAM] VERDICT psraminit=PASS_SIZE_8MB_PREINIT "
				   "(8MB が読めた＝仕様どおり。**カーネル起動前に初期化し**、"
				   "タスク文脈まで帳簿が生き残っている。これは「使える」ではない——"
				   "読み書きは次の判定で確かめる)");
	}
	else if (sz > 0U) {
		m5_log_now("[PSRAM] VERDICT psraminit=PASS_SIZE_OTHER_PREINIT "
				   "(初期化は通ったがサイズが 8MB でない。値は上のログ。"
				   "仕様と食い違うので鵜呑みにせず調べること)");
	}
	else {
		m5_log_now("[PSRAM] VERDICT psraminit=FAIL_SIZE_ZERO "
				   "(初期化は ESP_OK なのにサイズが 0＝**信用できない成功**)");
	}

	/*  ---- 読み書き（範囲全体・番地依存パターン） ---- */
	if (sz == 0U) {
		m5_log_now("[PSRAM] VERDICT psramrw=INCONCLUSIVE_NO_SIZE "
				   "(サイズが 0 なので読み書きは問えない。試験の不成立)");
	}
	else {
		int	ok = esp_psram_extram_test();

		m5_log_now_u32("[PSRAM]   extram_test の戻り値（1=OK）=", (unsigned int) ok);
		if (ok != 0) {
			m5_log_now("[PSRAM] VERDICT psramrw=PASS_ADDR_PATTERN_WHOLE_RANGE "
					   "(範囲全体に**番地に依存した値**(p^0xAAAAAAAA)を書いて全部"
					   "読み返せた＝**折り返していない本物の PSRAM**。"
					   "折り返していれば別の番地の値が読めて必ず落ちる)");
		}
		else {
			m5_log_now("[PSRAM] VERDICT psramrw=FAIL_ADDR_PATTERN "
					   "(書いた値が読み返せない箇所がある。折り返し・マップ長の誤り・"
					   "転送の不良のいずれか。件数と最初の番地は直前の IDF ログに出る)");
		}
	}

	/*  段階2b-2: キャッシュ整合の実測（未知1）。psramrw が通った後に行う。 */
	m5_psram_cache_check();

	m5_log_now("==== [PSRAM] END ====");
}

#endif /* M5_PSRAM */
