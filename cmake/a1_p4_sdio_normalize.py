#!/usr/bin/env python3
#
#  段 7a: SDIO ホストドライバの取込み監査用「正規化」
#
#  出典（P4 repo の fmp3_sdmmc.{c,h}）と取込み先（esp/p4sdio/p4sdio_host.{c,h}）を
#  同じ土俵に載せるための正規化である。**意味を変える差だけが残る**ようにする:
#
#    - コメント（/* */ と //）を落とす … 本 repo 側はコメントを全面的に書き直したので、
#      残すと差分が「ほぼ全部」になり、監査の目が効かなくなる
#    - 空行を落とし、行頭・行末の空白を除き、内部の空白列を 1 個へ畳む
#      … タブ／スペースの流儀差（移植元は 4 空白、本 repo は TAB）を吸収する
#    - **宣言済みの改名**を適用する（下表）。改名は「意味の変更ではない」ので、
#      これを残すと本物の変更が埋もれる
#
#  ここで吸収**しない**もの（＝差分として必ず出るべきもの）:
#    割込み確保の作法（D-3）、GPIO バンク対応（D-2）、ボード層の分離（D-8）、
#    診断カウンタ（D-9）、ドライブ強度（D-5）、出力手段（D-6）、削除した死にコード（D-7）。
#
import re
import sys

#  宣言済みの改名（長いものから当てる）
RENAMES = [
	("FMP3_SDMMC_H", "P4SDIO_HOST_H"),
	("FMP3_SDIO_BLOCK_SIZE", "P4SDIO_BLOCK_SIZE"),
	("FMP3_SDIO_WAIT_FOREVER", "P4SDIO_WAIT_FOREVER"),
	("SDMMC_SEM_EVT", "P4SDIO_SEM_EVT"),
	("SDMMC_SEM_IO", "P4SDIO_SEM_IO"),
	("SDMMC_MTX", "P4SDIO_MTX"),
	("SDMMC_DEBUG", "P4SDIO_DEBUG"),
	("fmp3_sdmmc_host_init", "p4sdio_host_init"),
	("fmp3_sdmmc_last_resp", "p4sdio_last_resp"),
	("fmp3_sdmmc_last_err", "p4sdio_last_err"),
	("fmp3_sdmmc_isr", "p4sdio_isr"),
	("fmp3_sdio_card_init", "p4sdio_card_init"),
	("fmp3_sdio_read_reg", "p4sdio_read_reg"),
	("fmp3_sdio_write_reg", "p4sdio_write_reg"),
	("fmp3_sdio_read_bytes", "p4sdio_read_bytes"),
	("fmp3_sdio_write_bytes", "p4sdio_write_bytes"),
	("fmp3_sdio_read_blocks", "p4sdio_read_blocks"),
	("fmp3_sdio_write_blocks", "p4sdio_write_blocks"),
	("fmp3_sdio_wait_int", "p4sdio_wait_int"),
	("fmp3_sdio_slave_reset", "p4sdio_board_slave_reset"),
	#  構成値（D-1: .c 直書き → p4sdio_pins.h）
	("GPIO_SDIO_CLK", "P4SDIO_GPIO_CLK"),
	("GPIO_SDIO_CMD", "P4SDIO_GPIO_CMD"),
	("GPIO_SDIO_D0", "P4SDIO_GPIO_D0"),
	("GPIO_SDIO_D1", "P4SDIO_GPIO_D1"),
	("GPIO_SDIO_D2", "P4SDIO_GPIO_D2"),
	("GPIO_SDIO_D3", "P4SDIO_GPIO_D3"),
	("GPIO_SLAVE_RESET", "P4SDIO_SLAVE_RST_GPIO"),
]

#  `SLOT` 単独（`SDMMC_INTMASK_IO_SLOT1` の一部に当たらないよう単語境界で）
SLOT_RE = re.compile(r"\bSLOT\b")


def strip_comments(text):
	out = []
	i = 0
	n = len(text)
	while i < n:
		c = text[i]
		if c == '"' or c == "'":
			q = c
			out.append(c)
			i += 1
			while i < n:
				if text[i] == "\\":
					out.append(text[i:i + 2])
					i += 2
					continue
				out.append(text[i])
				if text[i] == q:
					i += 1
					break
				i += 1
			continue
		if text.startswith("/*", i):
			j = text.find("*/", i + 2)
			j = n if j < 0 else j + 2
			#  改行は残す（行の対応を壊さないため）
			out.append("\n" * text.count("\n", i, j))
			i = j
			continue
		if text.startswith("//", i):
			j = text.find("\n", i)
			i = n if j < 0 else j
			continue
		out.append(c)
		i += 1
	return "".join(out)


def normalize(path):
	with open(path, encoding="utf-8") as f:
		text = f.read()
	text = strip_comments(text)
	for a, b in RENAMES:
		text = re.sub(r"\b" + re.escape(a) + r"\b", b, text)
	text = SLOT_RE.sub("P4SDIO_SLOT", text)
	lines = []
	for ln in text.split("\n"):
		ln = re.sub(r"[ \t]+", " ", ln).strip()
		if ln:
			lines.append(ln)
	return lines


def main():
	out = []
	for p in sys.argv[1:]:
		out.extend(normalize(p))
	sys.stdout.write("\n".join(out) + "\n")


if __name__ == "__main__":
	main()
