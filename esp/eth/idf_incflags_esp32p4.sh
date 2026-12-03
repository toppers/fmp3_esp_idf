#!/bin/bash
#  esp_eth をコンパイルするときに IDF が使っている -I の一覧を、既存の IDF ビルドから採取する。
#  ======================================================================================
#  段E（2026-08-15）。機構の移植元: P4 repo `eth_p4_module/apps/_build_eth_common.sh:352-370`。
#
#  【なぜ採取するのか】FMP3 側（CMake）でコンパイルする eth のグルー
#  （eth_os_fmp3.c / netif_esp_eth.c / eth_conn_common.c）は IDF のヘッダ
#  （esp_eth.h・esp_intr_alloc.h・soc/interrupts.h・sdkconfig.h …）を必要とする。
#  その探索路を手で書き写すと **IDF を上げた瞬間に静かに古くなる**ので、
#  実際のコンパイル命令から採る。
#
#  【使う側は -idirafter にすること】FMP3 側のヘッダ（kernel.h 等）と、
#  eth の FreeRTOS シム（esp/eth/os/shim_include）を**必ず先に**解決させるため。
#  -idirafter は -I と標準システムディレクトリを使い切った後に見られる。
#
#  出力: 1 行 1 ディレクトリ（-I は付けない）。
set -u
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
BD="${ETH_IDF_BUILD_DIR:-$REPO/fmp3/target/m5stamp_esp32p4_gcc/tools/fmp_loader/build}"
OBJ="esp-idf/esp_eth/CMakeFiles/__idf_esp_eth.dir/src/esp_eth.c.obj"

[ -f "$BD/build.ninja" ] || { echo "採取元の IDF ビルドが無い: $BD/build.ninja" >&2; exit 1; }
command -v ninja >/dev/null || { echo "ninja が無い（. esp-idf/export.sh を先に）" >&2; exit 1; }

cd "$BD" || exit 1
cmd="$(ninja -t commands "$OBJ" 2>/dev/null | tail -1)"
[ -n "$cmd" ] || { echo "コンパイル命令を採取できない: $OBJ" >&2; exit 1; }

#  【注意】ここで `for ... done | sort -u` と書くと、ループが**サブシェル**になり
#  件数カウンタが外へ出てこない（＝fail-closed の検査が常に発火する）。
#  いったん変数へ溜めてから数える。
out=""
for tok in $cmd; do
    case "$tok" in
        -I*) d="${tok#-I}" ;;
        *) continue ;;
    esac
    #  相対パスはビルドディレクトリ基準
    case "$d" in /*) ;; *) d="$BD/$d" ;; esac
    [ -d "$d" ] || continue
    #
    #  【除外・実測で必要だった】IDF の lwip **port** ヘッダ（components/lwip/include・
    #  components/lwip/port/**）を出してはいけない。あそこの `lwip/sockets.h` は
    #  本物の lwIP ヘッダを取り込んだうえで `lwip_accept` 等を **static inline** で
    #  上書き宣言する IDF 独自のラッパで、本物（非 static 宣言）と衝突して
    #      error: static declaration of 'lwip_accept' follows non-static declaration
    #  になる（2026-08-15 実測）。本構成の lwIP は submodule の **src** ツリーを
    #  自前 port（esp/eth/lwip_port）でビルドしたものなので、IDF port 側は不要である。
    #
    case "$d" in
        */components/lwip/*) continue ;;
    esac
    out="$out$d
"
done
out="$(printf '%s' "$out" | sort -u)"
n=$(printf '%s' "$out" | /usr/bin/grep -c . )

#  1 本も採れなかったら黙って空を返さない（fail-closed）
[ "$n" -gt 0 ] || { echo "-I を 1 本も採取できなかった" >&2; exit 1; }
printf '%s\n' "$out"
exit 0
