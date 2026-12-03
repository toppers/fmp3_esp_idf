#!/bin/bash
#
#  ESP32-P4 統合 段2: CMake の成果物から方式(a) 用の libfmp3.a を作る
#  ------------------------------------------------------------------
#  正本の計画: 非公開作業記録/20260814-p4-integration-plan/PLAN.md §3 段2
#  判定基準  : 非公開作業記録/20260814-p4-stage2/AC.md
#
#  上流（svn）の対応物は
#    target/m5stamp_esp32p4_gcc/tools/fmp_loader/build_fmp3_lib.sh:73-88
#  で、そこでやっていること（＝本台本が再現すること）は次の 3 つだけである:
#
#    (1) 各 obj の .text を .iram1.fmptext へ改名する。
#        FMP3 の巨大な .text を IDF の .flash.text(XIP) へ足すと flash MMU 窓
#        (.flash_rodata_dummy) と overlap するので、内部 RAM(IRAM) 実行へ回す。
#        （FMP3 は元々 RAM 実行前提。start.S 等 asm の jal(±1MB) が同一 IRAM に収まる、
#          という副次的な理由も上流コメント :50-55 に書かれている。）
#    (2) 各 obj の .kernel_data_CLS_* / .stack_CLS_* を .data.fmp<name> へ改名する。
#        IDF の sections.ld は *(.data .data.*) で拾うので、改名すれば外部 lib でも
#        IDF の .data 配置・初期化(flash→RAM コピー)に自動的に乗る。
#        改名しないと orphan section になって overlap する（上流 :62-72）。
#        PRC 数（クラス数）に依存しないよう、**実在するセクションを走査して**決める。
#    (3) cfg pass1 の中間生成物（cfg1_out 系）を archive から除外する。
#        sta_ker/_kernel_istkpt_table 等のスタブ定義を含み、最終リンクで使う
#        kernel_cfg.o(pass2) と "multiple definition" になる（上流 :83-86）。
#
#  上流との違い（意図的なもの・2 点だけ）:
#    - 入力が configure.rb+make の objs/*.o ではなく **CMake（Ninja）の *.obj** である。
#      CMakeFiles/fmp3.dir（libfmp3.a 相当）と CMakeFiles/fmp.dir（start.S・アプリ・
#      非TECS版システムサービス）の 2 つが対象で、CMakeFiles/cfg1_out.dir が上記(3)に当たる。
#    - **CMake の .obj を書き換えない**。上流は objcopy を in-place でかけるが、
#      それをやると ninja が「最新」と思っている obj の中身がすり替わり、
#      次に fmp を再リンクしたときに何が起きるかが不定になる。
#      よって **staging ディレクトリへ複製してから** objcopy する（元は無傷）。
#
#  使い方:
#    bash cmake/a1_p4_make_libfmp3.sh <build-dir> [<out-lib>]
#      既定の <out-lib> は <build-dir>/libfmp3.a
#    環境変数 OBJCOPY / OBJDUMP / AR でツールを上書きできる（既定は riscv32-esp-elf-*）。
#
set -u

BUILD="${1:-}"
OUT="${2:-}"
[ -n "$BUILD" ] || { echo "使い方: $0 <build-dir> [<out-lib>]" >&2; exit 2; }
[ -d "$BUILD" ] || { echo "[p4-libfmp3] build dir が無い: $BUILD" >&2; exit 2; }
OUT="${OUT:-$BUILD/libfmp3.a}"

OBJCOPY="${OBJCOPY:-riscv32-esp-elf-objcopy}"
OBJDUMP="${OBJDUMP:-riscv32-esp-elf-objdump}"
AR="${AR:-riscv32-esp-elf-ar}"
for t in "$OBJCOPY" "$OBJDUMP" "$AR"; do
    command -v "$t" >/dev/null || { echo "[p4-libfmp3] ツールが無い: $t" >&2; exit 2; }
done

STAGE="$BUILD/libfmp3_stage"
rm -rf "$STAGE"; mkdir -p "$STAGE" || exit 2

#
#  対象 obj の収集。
#    含める : CMakeFiles/fmp3.dir/**  （カーネル・arch・chip・target・kernel_cfg）
#             CMakeFiles/fmp.dir/**   （start.S・アプリ・syssvc・library・chip_serial）
#    除ける : CMakeFiles/cfg1_out.dir/** （上流 :83-86 と同じ理由）
#
#  重要: ここは「見つからなくても空で成功する」を作らないこと。0 件なら止める。
#
mapfile -t OBJS < <(find "$BUILD" \
    \( -path '*/CMakeFiles/fmp3.dir/*' -o -path '*/CMakeFiles/fmp.dir/*' \) \
    -name '*.obj' -type f | sort)
if [ "${#OBJS[@]}" -eq 0 ]; then
    echo "[p4-libfmp3] 対象 obj が 0 件（fmp3.dir / fmp.dir が見つからない）。ビルドが済んでいるか確認すること" >&2
    exit 1
fi
#  cfg1_out.dir が本当に除外されているかを声に出して確かめる（除外の空振りを検出する）
NCFG=$(find "$BUILD" -path '*/CMakeFiles/cfg1_out.dir/*' -name '*.obj' -type f | wc -l)
if [ "$NCFG" -eq 0 ]; then
    echo "[p4-libfmp3] cfg1_out.dir の obj が 1 つも無い。ビルド構成が想定と違う（除外が空振りしている恐れ）" >&2
    exit 1
fi

#  staging へ複製（basename を .o にして上流の見た目に合わせる）。
#  basename の衝突は静かな取りこぼしになるので fail-closed で弾く。
for o in "${OBJS[@]}"; do
    b="$(basename "$o")"; b="${b%.obj}"        # 例: task.c.obj -> task.c
    b="${b%.c}"; b="${b%.S}"; b="${b%.s}"      # -> task
    if [ -e "$STAGE/$b.o" ]; then
        echo "[p4-libfmp3] obj 名が衝突した: $b.o （$o）。archive で取りこぼす" >&2
        exit 1
    fi
    cp -p "$o" "$STAGE/$b.o" || exit 1
done

#  (1)(2) の改名
for o in "$STAGE"/*.o; do
    args=(--rename-section .text=.iram1.fmptext)
    #  実在するセクションだけを対象にする（PRC 数に依存しない）
    secs=$("$OBJDUMP" -h "$o" | awk '/\.kernel_data_CLS_|\.stack_CLS_/{print $2}')
    for s in $secs; do
        san=$(echo "$s" | sed 's/[^A-Za-z0-9]/_/g')
        args+=(--rename-section "$s=.data.fmp$san")
    done
    "$OBJCOPY" "${args[@]}" "$o" "$o" || { echo "[p4-libfmp3] objcopy 失敗: $o" >&2; exit 1; }
done

rm -f "$OUT"
"$AR" crs "$OUT" "$STAGE"/*.o || { echo "[p4-libfmp3] ar 失敗" >&2; exit 1; }

#  改名が実際に効いたことを、生成物側で確かめる（「走ったつもり」を作らない）。
#  .text が 1 つでも残っていたら IDF の .flash.text へ落ちて overlap するので止める。
LEFT=$("$OBJDUMP" -h "$OUT" | awk '$2==".text"{n++} END{print n+0}')
if [ "$LEFT" -ne 0 ]; then
    echo "[p4-libfmp3] .text が $LEFT 個残っている（改名が効いていない）" >&2
    exit 1
fi
GOT=$("$OBJDUMP" -h "$OUT" | awk '$2==".iram1.fmptext"{n++} END{print n+0}')
if [ "$GOT" -eq 0 ]; then
    echo "[p4-libfmp3] .iram1.fmptext が 1 つも無い（改名が空振りしている）" >&2
    exit 1
fi

echo "[p4-libfmp3] built: $OUT (${#OBJS[@]} objs, .iram1.fmptext=$GOT, .text=0)"
