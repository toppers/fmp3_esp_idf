#!/usr/bin/env python3
#
#  段7b 取込み監査の正規化器（7a の `a1_p4_sdio_normalize.py` と同型）
#
#  何をするか
#    出典（P4 repo `wifi_p4_module/os_adapter/`）と取込み先（`esp/p4hosted/`）を
#    突き合わせるとき、**申告した改名だけ**を吸収して、それ以外の差を残す。
#
#  何を吸収してはならないか（吸収したら監査が意味を失う）
#    D-2 esp_event 依存の除去（`_h_event_*` のスタブ化）
#    D-3 `_h_printf` の同期出力化
#    D-4 crosscore ISR（線17）の削除
#    D-5 cfg からの SDMMC オブジェクト宣言の削除
#    D-6 カード初期化クロックの構成値化
#    D-7 vtable 契約ヘッダの include
#    D-8 待ち/変換の計数
#    ⇒ これらは `IMPORT_DIFF.txt` に**差分として現れる**のが正しい。
#
#  使い方: a1_p4_hosted_normalize.py <file> [<file> ...]   （標準出力へ）
#
import re
import sys

#  申告した改名（D-1）。**長いものから先に**適用する（前方一致の取り違えを防ぐ）。
RENAMES = [
    ("fmp3_hosted_osi_init",     "p4hosted_osi_init"),
    ("fmp3_hosted_pools.c",      "p4hosted_pools.c"),
    ("fmp3_hosted_osi.cfg",      "p4hosted.cfg"),
    ("fmp3_hosted_osi.h",        "p4hosted_osi.h"),
    ("fmp3_hosted_osi.c",        "p4hosted_osi.c"),
    ("FMP3_HOSTED_OSI_H",        "P4HOSTED_OSI_H"),

    ("fmp3_sdmmc_host_init",     "p4sdio_host_init"),
    ("fmp3_sdio_slave_reset",    "p4sdio_board_slave_reset"),
    ("fmp3_sdio_write_blocks",   "p4sdio_write_blocks"),
    ("fmp3_sdio_read_blocks",    "p4sdio_read_blocks"),
    ("fmp3_sdio_write_bytes",    "p4sdio_write_bytes"),
    ("fmp3_sdio_read_bytes",     "p4sdio_read_bytes"),
    ("fmp3_sdio_write_reg",      "p4sdio_write_reg"),
    ("fmp3_sdio_read_reg",       "p4sdio_read_reg"),
    ("fmp3_sdio_card_init",      "p4sdio_card_init"),
    ("fmp3_sdio_wait_int",       "p4sdio_wait_int"),
    ("FMP3_SDIO_WAIT_FOREVER",   "P4SDIO_WAIT_FOREVER"),
    ("FMP3_SDIO_BLOCK_SIZE",     "P4SDIO_BLOCK_SIZE"),
    ("fmp3_sdmmc.h",             "p4sdio_host.h"),
    ("fmp3_sdmmc.c",             "p4sdio_host.c"),

    ("SDMMC_SEM_EVT",            "P4SDIO_SEM_EVT"),
    ("SDMMC_SEM_IO",             "P4SDIO_SEM_IO"),
    ("SDMMC_MTX",                "P4SDIO_MTX"),
]


def apply_renames(text):
    for old, new in RENAMES:
        text = re.sub(r"(?<![0-9A-Za-z_])" + re.escape(old) + r"(?![0-9A-Za-z_])",
                      new, text)
    return text


def strip_comments(text):
    """文字列リテラルを壊さずにコメントを落とす。行数は保つ（後段で潰す）。"""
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
                out.append(text[i])
                if text[i] == "\\":
                    if i + 1 < n:
                        out.append(text[i + 1])
                        i += 2
                        continue
                elif text[i] == q:
                    i += 1
                    break
                i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * text.count("\n", i, j))
            i = j
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            i = j
            continue
        out.append(c)
        i += 1
    return "".join(out)


def main():
    for path in sys.argv[1:]:
        with open(path) as f:
            t = f.read()
        t = apply_renames(t)
        t = strip_comments(t)
        for line in t.split("\n"):
            line = " ".join(line.split())
            if line:
                sys.stdout.write(line + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
