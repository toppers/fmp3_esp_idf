#!/bin/bash
#
#  段T5（2026-08-16）: 上流 M5GFX の**キャッシュ書き戻しの枝が生きている**ことの監査
#  ============================================================================
#  何を検査するか:
#    `m5/M5GFX/src/lgfx/v1/panel/Panel_FrameBufferBase.cpp:27-44` は
#
#        #if __has_include(<esp_cache.h>)
#         #include <esp_cache.h>
#        #endif
#        #if defined (ESP_CACHE_MSYNC_FLAG_DIR_C2M)
#         __attribute__((weak)) int Cache_WriteBack_Addr(uint32_t, uint32_t) {...}
#         #define LGFX_USE_CACHE_WRITEBACK_ADDR
#        #endif
#
#    という形をしている。**`esp_cache.h` が include 路に無ければ、この枝は
#    黙って消える**——コンパイルは通り、リンクも通り、実機でも起動する。
#    ただし描いた内容が PSRAM へ書き戻されないので、DPI が読むのは古い行に
#    なる（P4 の外部メモリは L2 担当。段v-2 §3-3 で実際に踏んだ型の欠陥）。
#
#  ⇒ **`Cache_WriteBack_Addr` の定義が obj に在ることを nm で確かめる。**
#    定義が在る＝マクロが立った＝`display()` の書き戻しコードが生きている。
#
#  positive control（この検査が実際に検出できることの実演）:
#      cmake ... -DA1_P4_GFX_NC_NOCACHEWB=ON
#    で `components/esp_mm/include` を探索路から外すと、この検査が rc=1 で
#    落ちなければならない。**落ちなければ検査の方が壊れている。**
#
#  使い方: a1_p4_gfx_cachewb_audit.sh <obj> [<obj> ...]
#
set -u

NM="${NM:-riscv32-esp-elf-nm}"
if ! command -v "$NM" >/dev/null 2>&1; then
    echo "T5-cachewb: 中止: $NM が見つからない（PATH を確かめること）" >&2
    exit 1
fi

target=""
for o in "$@"; do
    case "$o" in
        *Panel_FrameBufferBase*.o|*Panel_FrameBufferBase*.obj) target="$o" ;;
    esac
done

if [ -z "$target" ]; then
    echo "T5-cachewb: 中止: Panel_FrameBufferBase の obj が引数に無い" >&2
    echo "  渡された obj: $#" >&2
    exit 1
fi
if [ ! -f "$target" ]; then
    echo "T5-cachewb: 中止: obj が存在しない: $target" >&2
    exit 1
fi

#
#  `T`(強い定義) か `W`(weak 定義) を探す。`U`(未定義参照) は定義ではない。
#
#  **名前は C++ のマングル名である**（2026-08-16・初回実行で判明）。
#  上流の定義はファイル冒頭・`namespace lgfx` の**外**に在るが、
#  `extern "C"` は付いていないので `.cpp` の中では C++ リンケージになる:
#      00000000 W _Z20Cache_WriteBack_Addrmm
#  最初この検査は `^... [TW] Cache_WriteBack_Addr$` としており、
#  **枝は生きているのに不合格を出した**（壊れていたのは検査の方）。
#  ⇒ 素の名前とマングル名の**両方**を受ける。
#  `_Z20Cache_WriteBack_Addr` は「長さ 20 の識別子」の意味なので、
#  引数型（末尾 `mm` 等）に依存しないよう接頭辞で照合する。
#
if "$NM" "$target" 2>/dev/null \
        | grep -qE '^[0-9a-f]* [TW] (Cache_WriteBack_Addr$|_Z20Cache_WriteBack_Addr)'; then
    echo "T5-cachewb: OK  Cache_WriteBack_Addr が定義されている ($(basename "$target"))"
    #  合わせて、実際に msync を呼んでいることも見る（定義が空でないこと）
    if "$NM" "$target" 2>/dev/null | grep -qE '^ *U esp_cache_msync$'; then
        echo "T5-cachewb: OK  esp_cache_msync を参照している（書き戻しの実体が在る）"
    else
        echo "T5-cachewb: **不合格** 定義は在るが esp_cache_msync を参照していない" >&2
        exit 1
    fi
    exit 0
fi

echo "T5-cachewb: **不合格** Cache_WriteBack_Addr の定義が無い" >&2
echo "  obj: $target" >&2
echo "  意味: 上流のキャッシュ書き戻しの枝（LGFX_USE_CACHE_WRITEBACK_ADDR）が" >&2
echo "        立っていない。<esp_cache.h> が include 路に無いか、" >&2
echo "        ESP_CACHE_MSYNC_FLAG_DIR_C2M が定義されていない。" >&2
echo "  帰結: 描いた内容が PSRAM へ書き戻されず、DPI が古い行を読む" >&2
echo "        （**起動はするが絵が静かに壊れる**）。" >&2
echo "  該当シンボル一覧:" >&2
"$NM" "$target" 2>/dev/null | grep -i cache >&2 || echo "    (Cache 系のシンボルは 1 つも無い)" >&2
exit 1
