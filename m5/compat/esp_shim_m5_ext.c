/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — M5対応 esp_shim 拡張（C実装）
 *
 *  Copyright (C) 2026 by Embedded and Real-Time Systems Laboratory
 *              Graduate School of Information Science, Nagoya Univ., JAPAN
 *
 *  上記著作権者は，本ソフトウェアをTOPPERSライセンス（条件は他のソー
 *  スファイルの先頭コメントを参照）の下で利用することを許諾する．本ソ
 *  フトウェアは無保証で提供される．
 */

/*
 *  esp_shim_log_emerg / esp_shim_get_core_id の実装。
 *
 *  esp/shim/esp_shim.c ではなく本ファイルに置く理由：esp_shim.c は
 *  Wi-Fi/BLE golden 構成の SEAM_OBJS に直接コンパイルされ，このビルドは
 *  未使用シンボルを dead-code-elimination で除去しない（実測）。本ファイルは
 *  M5 ビルドのみがコンパイル・リンクし，golden 5構成のソース列挙には
 *  含まれないため，golden バイナリへ影響しない。
 *
 *  宣言は esp/shim/esp_shim.h（Cコンシューマ向け）と esp_shim_public.h の
 *  __cplusplus ブロック（C++コンシューマ向け前方宣言）の両方にある。
 *  実装は本ファイル1本のみ（single source of truth）。
 */

#include <kernel.h>
#include <t_syslog.h>
#include <stdarg.h>
#include <stdio.h>

#include "esp_shim.h"

void
esp_shim_log_emerg(const char *format, ...)
{
	char	buf[128];
	va_list	args;

	va_start(args, format);
	vsnprintf(buf, sizeof(buf), format, args);
	va_end(args);
	syslog(LOG_EMERG, "%s", buf);
}

/*
 *  実行中コアの0起点ID。get_pid()（1起点PRCID・通常のexternカーネル
 *  サービスコール）から変換する。
 *  get_my_prcidx()（アーキ層のInline=static inline関数）を使う実装を
 *    最初に試したが，blob構成（S3-BLE等）のesp_shim.oリンクで
 *    undefined referenceになった（当該構成のkernel.hインクルード連鎖では
 *    static inline本体が可視にならないため，static inlineとして解決
 *    されず外部シンボル参照が残る）。get_pid()は全構成で確実にリンクする。
 */
int32_t
esp_shim_get_core_id(void)
{
	ID	prcid = 1;

	(void) get_pid(&prcid);
	return (int32_t) (prcid - 1);
}

/*
 *  ------------------------------------------------------------------
 *  クリティカルセクション（B-3 修正・2026-07-21／2コア安全化・2026-08-08）
 *
 *  ■なぜここに置くか
 *    esp_shim_int_disable/restore は esp/shim/esp_shim.c にも同名実装が
 *    あるが，esp_shim.c は esp_shim_cfg.h / diag_recorder.h /
 *    target_timer.h / psa/crypto.h に依存し（同ファイル 28-45 行），
 *    Wi-Fi/BT 構成専用である。M5 構成へ丸ごと持ち込むことはできない。
 *    実測：M5 構成（build/seam-s3-m5-uart/xip/fmp_xip.elf）には
 *    これらのシンボルが 1 件も無く，使えば fail-at-link だった。
 *    そこで rsil/wsr.ps の 2 命令だけを本 M5 専用 TU に複製する
 *    （esp_shim.c:162-181 と同一ロジック。変更時は両方を追随させること）。
 *    本ファイルは golden 10 構成のソース列挙に無いので golden に影響しない。
 *
 *  ■なぜ loc_cpu()/unl_cpu() ではなく rsil/wsr.ps 直叩きか（根拠）
 *    (1) unlock_cpu()（fmp3/arch/xtensa_gcc/common/core_kernel_impl.h:284-302）は
 *        `rsil %0, 0` で **INTLEVEL を無条件に 0 へ落とす**。退避値を復元
 *        しないので，ネストしたクリティカルセクションの内側で呼ぶと
 *        外側の禁止が解除される＝本 B-3 と同種の欠陥をカーネル API 側から
 *        持ち込むことになる。
 *    (2) さらに unlock_cpu() は既知の設計課題として INTENABLE を触らない
 *        （INTENABLE=0 カーネル契約違反として既知）。
 *    (3) rsil は「旧 PS 全体を返す／wsr.ps でそれを丸ごと戻す」対称な対で，
 *        INTENABLE には一切触れない。よって上記課題の影響を受けない。
 *    (4) esp/shim/esp_shim.c・esp/bt/bt_shim.c・esp/wifi/net/port/sys_arch.c
 *        の既存クリティカルセクションも全て同じ rsil/wsr.ps 写像であり，
 *        本ポートのシム層の一貫した作法である。
 *
 *  ■1コア（TNUM_PRCID<2）: 大域ネストカウンタ実装（B-3 修正時のまま不変）
 *    退避状態を mux に置くと，同一 mux の内側 enter が外側の退避値を
 *    「割込み禁止状態」で上書きし，外側 exit が禁止を復元してしまう
 *    （＝B-3。区間を抜けたのに割込みが開かない）。よって
 *    **退避状態はネストカウンタ付きの大域に持ち，最外の enter でのみ退避・
 *    最外の exit でのみ復元する**。golden 10 構成はすべて 1 コアなので，
 *    この分岐（下の `#else` 側）は 2026-07-21 の B-3 是正から 1 バイトも
 *    変えていない。
 *
 *  ■2コア（TNUM_PRCID>=2）: per-core 実装へ切替（2026-08-08・LX6 SMP対応）
 *    大域ネストカウンタのままだと，コア0とコア1が同時に enter/exit した
 *    場合にネスト深さが両コア分で合算され，どちらかのコアが「まだネストが
 *    残っている」と誤認して割込み禁止のまま抜ける（esp_shim_bt_crit_wifi.c
 *    の C-2 と同型の欠陥）。かつては「M5 はコア0単一文脈規約」を前提に
 *    検出のみ行い（フェーズ1 1-1 の fail-closed #error），LX6 の
 *    SMP+m5+factory 合成では `cmake/a1_xcore_notlinked_audit.sh` の
 *    M5CRIT 項目がリンク時に実体の残留を検出して止めていた
 *    （`非公開作業記録/20260808-lx6-smp-intr-redesign/RESULT.md` §2-3）——
 *    M5GFX の実描画がコア0で実際に本関数を呼ぶため「非リンク」を
 *    主張できず，S3 側の M5CRIT/M5QUE/ATOMIC64 と同じ回避経路が使えなかった。
 *
 *    esp/shim/esp_shim_bt_crit_wifi.c が段3-2 で確立した「退避状態を
 *    コア単位の配列に持つ」設計（共有ヘッダ esp_shim_xcore_crit.h）を使う。
 *
 *    **2026-08-08 は mux を渡さず（NULL）**——M5CRIT は periph_ctrl 等の
 *    ような両コアが取り合う共有ハードウェア資源を守っているわけではなく，
 *    nest[]/saved[] をコア単位に分離することだけが目的だった（xcore_crit.h
 *    側は mux==NULL のとき所有権 CAS をまるごと skip する）。直したのは
 *    「割込み禁止状態の退避・復元がコアをまたいで壊れる」（B-3型）ことだけで，
 *    **M5 の実際のハードウェア資源へのコア間相互排他は「M5 タスクはコア0
 *    固定」という規約に依存したまま**という限定が付いていた。
 *
 *    **C-3 項目5（2026-08-15）で mux を実際に渡す形へ変更した**
 *    （M5QUE/ATOMIC64 と同じ型。`非公開作業記録/20260814-m5que-atomic64-xcore/`）。
 *    `esp_shim_m5_crit_mux`（CAS ベースの再入可能スピンロック）を渡すことで，
 *    コア1 が同時に M5CRIT 区間へ入ってもブロックされる——「M5 タスクは
 *    コア0固定」規約が破れても（PRC2 に束縛されたタスク/ISR が
 *    portENTER_CRITICAL* 系＝本関数へ到達するようになっても）安全になった。
 *    旧実装の違反検出カウンタ（`esp_shim_m5_crit_viol_core`）はこの分岐には
 *    存在しない点は変わらない（下の 1コア分岐にのみ実体がある。M5QUE/
 *    ATOMIC64 と同じ限定）。詳細は
 *    `非公開作業記録/20260815-c3-smallitems/item5-m5crit-mux.md`。
 *
 *    ⇒ 2026-08-06 の fail-closed #error は撤去したまま（「実体が単一コア専用
 *    のまま」という #error の前提——nest/saved が大域スカラであること
 *    ——が崩れたため）。`cmake/a1_xcore_notlinked.conf` の M5CRIT 項目も
 *    同じ理由で削除済み（残る M5QUE/ATOMIC64 は別項目として既に対応済み）。
 *  ------------------------------------------------------------------
 */
#ifndef TNUM_PRCID
#error "esp_shim_m5_ext.c: TNUM_PRCID が見えていない（分岐を選べない）"
#endif

#ifndef M5_USE_ESP_SHIM	/* 合成構成では esp/shim が定義する（多重定義になる） */
uint32_t
esp_shim_int_disable(void)
{
	uint32_t	state;

	/* PS.INTLEVEL を 15 へ上げ，旧 PS 全体を返す（esp_shim.c:162-172 と同一） */
	Asm("rsil %0, 15" : "=r"(state) :: "memory");
	return(state);
}

void
esp_shim_int_restore(uint32_t state)
{
	/* 旧 PS を丸ごと復元（INTENABLE には触れない。esp_shim.c:175-181 と同一） */
	Asm("wsr.ps %0; rsync" :: "r"(state) : "memory");
}
#endif /* !M5_USE_ESP_SHIM */

#if TNUM_PRCID >= 2

/*
 *  2コア: esp_shim_bt_crit_wifi.c の段3-2 が確立した共有部品を使う。
 *
 *  C-3 項目5（2026-08-15）: 2026-08-08 は mux=NULL（所有権 CAS を丸ごと
 *  skip、ネスト状態の per-core 化だけ）で「M5 タスクはコア0固定」規約に
 *  依存したままだった。M5QUE/ATOMIC64（非公開作業記録/20260814-m5que-atomic64-xcore/、
 *  同じ esp_shim_xcore_crit.h を使うが mux を実際に渡す設計）と同じ型を
 *  M5CRIT にも適用し、**規約に依存しないコア間相互排他**へ切替える。
 *
 *  M5CRIT が守る資源（M5GFX/M5Unified の内部状態）は M5QUE/ATOMIC64ほど
 *  「複数コアが同時に触る」実績は無いが、mux を渡すこと自体のコストは
 *  無視できる程度（CAS 1〜2回）であり、「コア0固定を破る呼び手が増えたら
 *  壊れる」という脆い前提を消せるなら渡さない理由が無い、というのが
 *  本項目の判断。
 *
 *  1コア分岐にあった `esp_shim_m5_crit_viol_core`/`_viol_under`（規約
 *  違反・下溢れの検出カウンタ）は，この分岐には**存在しない**（M5QUE/
 *  ATOMIC64 と同様）。`esp_shim_xcore_crit_exit()` は mux 実体ありでも
 *  ネスト下溢れ（enter せず exit）を検出して `viol_exit_owner` へ数える
 *  だけで assert はしない（esp_shim_xcore_crit.h の設計）。1コア分岐との
 *  対称性を期待しないこと（M5QUE/ATOMIC64 の前例と同じ限定）。
 */
#include "esp_shim_xcore_crit.h"

static struct esp_shim_xcore_crit_state	esp_shim_m5_crit_state =
											ESP_SHIM_XCORE_CRIT_STATE_INIT;
static struct esp_shim_xcore_mux		esp_shim_m5_crit_mux = { 0U, 0U };

void
esp_shim_m5_enter_critical(void)
{
	esp_shim_xcore_crit_enter(&esp_shim_m5_crit_state, &esp_shim_m5_crit_mux);
}

void
esp_shim_m5_exit_critical(void)
{
	esp_shim_xcore_crit_exit(&esp_shim_m5_crit_state, &esp_shim_m5_crit_mux);
}

#else /* TNUM_PRCID >= 2 */

/*
 *  ネスト状態（大域＝全 TU で 1 実体）。1コア専用（上のコメント参照）。
 */
volatile uint32_t	esp_shim_m5_crit_nest;		/* ネスト深さ */
static uint32_t		esp_shim_m5_crit_saved;		/* 最外 enter 時の PS */

/*  規約違反の検出カウンタ（テストが 0 であることを検査する） */
volatile uint32_t	esp_shim_m5_crit_viol_core;	/* コア0以外から呼ばれた */
volatile uint32_t	esp_shim_m5_crit_viol_under;	/* exit が enter より多い */

void
esp_shim_m5_enter_critical(void)
{
	uint32_t	state;

	/*  自コアの割込みを禁止する（rsil はコアローカル操作）。 */
	state = esp_shim_int_disable();

	if (esp_shim_m5_crit_nest == 0U) {
		esp_shim_m5_crit_saved = state;		/*  最外だけ退避 */
	}
	esp_shim_m5_crit_nest++;

	/*
	 *  コア0単一文脈規約の検査（A-1 是正・2026-07-21）。
	 *
	 *  旧実装は get_pid() で判定していたが，get_pid() はカーネルサービス
	 *  コールであり CHECK_UNL()（kernel/check.h）が sense_lock() を通す。
	 *  sense_lock()（fmp3/arch/xtensa_gcc/common/core_kernel_impl.h）は
	 *  PS.INTLEVEL != 0 を「ロック中」と判定するため，直前の rsil 15 の
	 *  せいで get_pid() は必ず E_CTX を返し，prcid を書かずに初期値 1 の
	 *  まま返る。結果，esp_shim_m5_crit_viol_core は**絶対に増えない**
	 *  （2026-07-21 ブランチレビュー A-1）。
	 *
	 *  修正：カーネルサービスコールを経由せず，arch 層の自コア判定
	 *  （fmp3/arch/xtensa_gcc/esp32s3/chip_kernel_impl.h の
	 *  get_my_prcidx()）と同一の機構＝ PRID 特殊レジスタの bit13 を
	 *  直読する。レジスタ読み出しのみで待ちに入らないため，rsil による
	 *  割込み禁止下・ネストの内側（INTLEVEL=15）のどちらでも常に有効。
	 *  コア0＝PRO_CPU は bit13=0。
	 */
	{
		uint32_t	prid;

		Asm("rsr.prid %0 \n\t"
			"extui %0, %0, 13, 1" : "=a"(prid));
		if (prid != 0U) {
			esp_shim_m5_crit_viol_core++;
		}
	}
}

void
esp_shim_m5_exit_critical(void)
{
	if (esp_shim_m5_crit_nest == 0U) {
		/*  enter していないのに exit された（下溢れ）。割込み状態は触らない。 */
		esp_shim_m5_crit_viol_under++;
		return;
	}
	esp_shim_m5_crit_nest--;
	if (esp_shim_m5_crit_nest == 0U) {
		esp_shim_int_restore(esp_shim_m5_crit_saved);	/*  最外だけ復元 */
	}
}

#endif /* TNUM_PRCID >= 2 */

/*
 *  現在の PS を読む（テスト用の観測点）。
 *  カーネルサービスコールを一切経由しないこと：unlock_cpu() が
 *    `rsil 0` で INTLEVEL を無条件に 0 へ落とすため，サービスコールを
 *    挟むと「割込みが復元された」ように見えてしまう（＝常に PASS する
 *    テストになる）。本関数は rsr.ps 1 命令のみ。
 */
uint32_t
esp_shim_m5_read_ps(void)
{
	uint32_t	ps;

	Asm("rsr.ps %0" : "=r"(ps));
	return(ps);
}
