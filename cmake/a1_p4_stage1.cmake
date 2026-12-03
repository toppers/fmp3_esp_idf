#
#  ESP32-P4 統合 段1: 受け皿の骨格（2026-08-14）
#  正本の計画: 非公開作業記録/20260814-p4-integration-plan/PLAN.md §3 段1
#  実施の記録: 非公開作業記録/20260814-p4-stage1/README.md
#
#  ============================================================================
#  このファイルが repo-root CMakeLists.txt から「早期に」include される理由
#  ============================================================================
#  repo-root の CMakeLists.txt（4,669 行）は seam boot（Xtensa 前提）の
#  消費側そのものである——`-mlongcalls` が無条件、`arch/xtensa_gcc` の
#  リテラルパスが約 12 箇所、esptool/XIP/2 パス PADDR、golden 汚染 assert が
#  (chip, variant) 対を直書き。段1 の目的は「P4 の ELF がリンクできる」ところ
#  までであって seam ではないので、**その経路には一切入らない**。
#
#  ⇒ repo-root CMakeLists.txt では `cmake_minimum_required()` の直後に
#     `if(DEFINED A1_CHIP AND A1_CHIP STREQUAL "esp32p4")` の 1 ブロックだけを
#     置き、本ファイルを include して `return()` する。
#     既存 12 preset は A1_CHIP を esp32p4 にしないので、この if は必ず偽になり、
#     **既存経路のコマンドラインは 1 バイトも変わらない**（構造的な主張）。
#     実測でも `PRESETS=ALL scripts/preset-matrix-run.sh` の 12 構成 sha256 が
#     前後で完全一致することを確かめてある（README の §非回帰）。
#
#  ============================================================================
#  使い方（段1 では preset を足さない＝判断点 F-1）
#  ============================================================================
#    export PATH="$HOME/tools/espressif/tools/riscv32-esp-elf/esp-14.2.0_20241119/riscv32-esp-elf/bin:$PATH"
#    cmake -S . -B build/p4-stage1 -G Ninja \
#      -DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/toolchain-riscv-esp32p4.cmake \
#      -DA1_CHIP=esp32p4
#    cmake --build build/p4-stage1
#  → build/p4-stage1/fmp（ELF）
#
#  【重要】実行はしない。P4 は QEMU に無く（Espressif QEMU の -machine help に
#    esp32p4 は出ない。PLAN §1-2 リスク3 の実測）、実機は段2 以降である。
#

if(NOT A1_CHIP STREQUAL "esp32p4")
    message(FATAL_ERROR "a1_p4_stage1.cmake は A1_CHIP=esp32p4 のときだけ読む")
endif()

#  再 configure でも同じ枝へ入るようキャッシュへ残す
set(A1_CHIP "${A1_CHIP}" CACHE STRING "target chip: esp32s3 (LX7) | esp32 (LX6) | esp32p4 (RV32)")

get_filename_component(A1_P4_REPO "${CMAKE_CURRENT_LIST_DIR}/.." REALPATH)

project(a1_p4_stage1 C ASM)

#
#  ----------------------------------------------------------------------------
#  ビルドディレクトリ綴りの非依存化（段P4G・2026-08-18）
#  ----------------------------------------------------------------------------
#  【問題】P4 の `xip/app_xip.bin` は **ビルドディレクトリの綴り**で変わっていた。
#   Xtensa 側は objcopy -O binary でロード内容だけを取り出すので DWARF は入らないが、
#   P4 は esptool elf2image を通すため、esptool が **ELF ファイル全体の sha256** を
#   app_desc の `app_elf_sha256` へ書き込む（cmake/a1_p4_seam_image.sh）。
#   ELF には DWARF 経由でビルドディレクトリの綴りが入る ⇒ 綴りが変われば sha が動く。
#
#  【機序（2026-08-18 実測）】綴りだけ違う 2 ディレクトリで建てた app_xip.bin の差は
#   **65 バイトのみ**で、その内訳は
#     - 0x00B0..0x00CF（32B） app_desc.app_elf_sha256
#     - 末尾 33B          esp_image の単純チェックサム 1B ＋ イメージ全体の SHA-256 32B
#   ＝すべて `app_elf_sha256` の下流である（ロード内容は 0 バイト差）。
#   ELF 側で綴りを含んでいた文字列は **ちょうど 4 本**（母集団＝ELF 全体を
#   `strings -a | grep <ビルドディレクトリ名>` で全数走査した結果）:
#     .debug_str      : DW_AT_comp_dir                       1 本
#     .debug_line_str : DW_AT_comp_dir / generated /
#                       generated/kernel_cfg.c               3 本
#   （どちらも SHF_MERGE|STRINGS なのでリンカが重複を畳んでいる。実測でも
#     .debug_str +16B・.debug_line_str +48B ＝ 綴りの伸び 16 文字 x 1 本 / x 3 本 と一致）
#
#  【対処】`-fdebug-prefix-map` でビルドディレクトリを**定数**へ畳む。
#   - `-fmacro-prefix-map`（既に下で渡している）は __FILE__ にしか効かない。DWARF には
#     効かないので、この問題には**効かない**（実測: 修正前の時点で既に渡っていた）。
#   - `-ffile-prefix-map` ではなく `-fdebug-prefix-map` を選ぶ: 前者は __FILE__ まで
#     巻き込むので、既に効いている `-fmacro-prefix-map=${A1_P4_REPO}/=` の畳み方
#     （リポジトリ相対）と競合しうる。ここで直したいのは DWARF だけである。
#   - 写像先は**綴りにもリポジトリの位置にも依らない定数**にする（相対形にすると
#     comp_dir が空になり、DWARF の相対パス解決の基準が消える）。
#   - **副作用**: gdb/OpenOCD から見た comp_dir が `/a1-build` になる。実ソースは
#     DW_AT_name が**絶対パス**なので解決に影響しない（実測: CMake は全ソースを
#     絶対パスで渡す）。影響を受けるのは build 配下の生成物（generated/kernel_cfg.c）
#     だけで、必要なら gdb 側で `set substitute-path /a1-build <builddir>`。
#   - **射程は P4 だけ**である。CMakeLists.txt は A1_CHIP=esp32p4 のとき本ファイルを
#     include して **return する**ので、Xtensa 12 構成のコマンドラインは
#     構造的に 1 文字も変わらない（実測でも 12 構成 0 行差）。Xtensa 側は
#     app_xip.bin に DWARF が入らないため、そもそも直す問題が無い。
#
#  【判定基準】「golden と一致すること」ではない（畳んだ分だけ golden 値は必ず動く）。
#   正しい基準は **綴りの違う 2 ディレクトリで app_xip.bin の sha256 が一致すること**、
#   かつ **この 1 行を外すと同じ手順で不一致に戻ること**（positive control）。
#   実演: 非公開作業記録/20260818-p4-golden-expansion/RESULT.md §1。
#
#  【残る依存（直していない）】
#   (a) **リポジトリの絶対パスの綴り**は DWARF の DW_AT_name に残るので、
#       リポジトリを別の綴りへ置くと P4 の app_xip.bin は動く（Xtensa 側は
#       -fmacro-prefix-map で解決済みだが、P4 は DWARF 経由なので同じ手が使えない
#       ——実ソースのパスまで畳むとデバッグが壊れる）。
#   (b) **デバッグ情報一般への敏感さ**は残る（コメント 1 行でも行番号表が動けば sha が動く）。
#       これを消すには elf2image に渡す ELF を strip する等、別の手当てが要る。
#
set(A1_P4_DEBUG_PREFIX_MAP_TO "/a1-build" CACHE STRING
    "DWARF に焼く CMAKE_BINARY_DIR の代替文字列（綴り非依存化。空にすると畳まない）")
if(NOT A1_P4_DEBUG_PREFIX_MAP_TO STREQUAL "")
    add_compile_options(-fdebug-prefix-map=${CMAKE_BINARY_DIR}=${A1_P4_DEBUG_PREFIX_MAP_TO})
else()
    message(STATUS "a1-p4: **negative control** ビルドディレクトリの綴りを畳まない")
endif()

#
#  ----------------------------------------------------------------------------
#  chip 層 pristine 監査（判断点 B-2 の担保・configure 時 fail-closed）
#  ----------------------------------------------------------------------------
#  fmp3/arch/riscv_gcc/esp32p4/ は fmp3_core（submodule）の同名ディレクトリの
#  複製である。片方だけ直しても**ビルドは通ってしまう**ので、乖離をここで止める。
#  repo 側にだけ在ってよいのは「上流に無い、段1 で新規に書いた」2 本だけ:
#    chip.cmake      … CMake 三点セットの chip 段（上流は Makefile.chip）
#    clic_kernel.py  … common/clic_kernel.trb の cfg_py 版（置き場所の理由は
#                      当該ファイル冒頭のコメント。common/ は pristine のため）
#
#  ★2026-09-18: `chip_kernel.py` をこの表から外した。段1 で書いたときは上流に
#  無かったが、fmp3_core の main が同じ変換（`chip_kernel.trb` の cfg_py 版）を
#  持つようになり、submodule pin を main のマージ結果へ移した時点で**両側に在る**
#  ファイルになった。複製を pristine と同一にして乖離を 0 にしてある（差は
#  ヘッダコメント 9 行だけで、`seam-p4-smp` の app_xip.bin が golden と
#  バイト一致することを実測して確かめた）。
set(A1_P4_CHIP_ADDED "chip.cmake,clic_kernel.py")
execute_process(
    COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_chip_pristine_audit.sh
            ${A1_P4_REPO}/fmp3/arch/riscv_gcc/esp32p4
            ${A1_P4_REPO}/fmp3/fmp3_core/arch/riscv_gcc/esp32p4
            ${A1_P4_CHIP_ADDED}
    RESULT_VARIABLE _a1_p4_audit_rc
    OUTPUT_VARIABLE _a1_p4_audit_out
    ERROR_VARIABLE  _a1_p4_audit_err)
if(NOT _a1_p4_audit_rc EQUAL 0)
    message(FATAL_ERROR
        "P4 chip 層の pristine 監査に失敗した（rc=${_a1_p4_audit_rc}）。\n"
        "${_a1_p4_audit_out}${_a1_p4_audit_err}")
endif()
string(STRIP "${_a1_p4_audit_out}" _a1_p4_audit_out)
message(STATUS "${_a1_p4_audit_out}")

#
#  ----------------------------------------------------------------------------
#  tools/ 取り込み監査（段2・configure 時 fail-closed）
#  ----------------------------------------------------------------------------
#  fmp3/target/m5stamp_esp32p4_gcc/tools/ の 7 本は svn からのバイト同一の
#  取り込みで、うち 4 本は ESP-IDF アプリ fmp_loader そのものである。
#  ここが無改変であることが「最終イメージの差は libfmp3.a の差だけ」という
#  段2 の A/B の前提（AC-1）なので、崩れたら configure を止める。
#
execute_process(
    COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_tools_import_audit.sh
    RESULT_VARIABLE _a1_p4_tools_rc
    OUTPUT_VARIABLE _a1_p4_tools_out
    ERROR_VARIABLE  _a1_p4_tools_err)
if(NOT _a1_p4_tools_rc EQUAL 0)
    message(FATAL_ERROR
        "P4 tools/ の取り込み監査に失敗した（rc=${_a1_p4_tools_rc}）。\n"
        "${_a1_p4_tools_out}${_a1_p4_tools_err}")
endif()
string(STRIP "${_a1_p4_tools_out}" _a1_p4_tools_out)
message(STATUS "${_a1_p4_tools_out}")

#
#  ----------------------------------------------------------------------------
#  target 層 取り込み監査（段5・configure 時 fail-closed）
#  ----------------------------------------------------------------------------
#  fmp3/target/m5stamp_esp32p4_gcc/ 直下の 26 本は svn からのバイト同一の取り込み
#  （段1）だが、**それを検査する仕組みが無かった**——chip 層と tools/ にはあるのに
#  ここだけ素通りで、実際に段E/段T1 の 2 本が申告なしに書き換わっていた（段5 で発見）。
#  段5 は target_test.h に意図的な乖離（INTNO2/3 追加）を入れるので、
#  **申告つきの乖離は許し、申告外の乖離は止める**監査を入れる。
#  申告の正本は fmp3/target/m5stamp_esp32p4_gcc/IMPORT_PROVENANCE.md。
#
execute_process(
    COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_target_import_audit.sh
    RESULT_VARIABLE _a1_p4_tgt_rc
    OUTPUT_VARIABLE _a1_p4_tgt_out
    ERROR_VARIABLE  _a1_p4_tgt_err)
if(NOT _a1_p4_tgt_rc EQUAL 0)
    message(FATAL_ERROR
        "target 層の取り込み監査に失敗した（rc=${_a1_p4_tgt_rc}）。\n"
        "${_a1_p4_tgt_out}${_a1_p4_tgt_err}")
endif()
string(STRIP "${_a1_p4_tgt_out}" _a1_p4_tgt_out)
message(STATUS "${_a1_p4_tgt_out}")

#
#  ----------------------------------------------------------------------------
#  テスト用割込み番号の衝突検査（段5・configure 時 fail-closed）
#  ----------------------------------------------------------------------------
#  INTNO1/2/3 が tick(CLINT mtime)・IPI(msip)・USB-Serial/JTAG・Ethernet(段E)・
#  IDF 慣行の予約線・test_dcre5 が「未登録」に使う線 と衝突していないことを、
#  **現物のヘッダから抽出して**照合する（cmake/a1_p4_intno_audit.sh）。
#  線が増えたときに黙って壊れるのを止めるため、毎 configure で走らせる。
#
execute_process(
    COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_intno_audit.sh
    RESULT_VARIABLE _a1_p4_int_rc
    OUTPUT_VARIABLE _a1_p4_int_out
    ERROR_VARIABLE  _a1_p4_int_err)
if(NOT _a1_p4_int_rc EQUAL 0)
    message(FATAL_ERROR
        "テスト用割込み番号の衝突検査に失敗した（rc=${_a1_p4_int_rc}）。\n"
        "${_a1_p4_int_out}${_a1_p4_int_err}")
endif()
string(REGEX REPLACE "\n.*" "" _a1_p4_int_head "${_a1_p4_int_out}")
string(REGEX MATCH "\\[p4-intno-audit\\] OK:[^\n]*" _a1_p4_int_ok "${_a1_p4_int_out}")
message(STATUS "${_a1_p4_int_ok}")

#
#  ----------------------------------------------------------------------------
#  三点セットへ渡す値
#  ----------------------------------------------------------------------------
#  target.cmake -> chip.cmake -> arch.cmake の連鎖は
#    fmp3/target/m5stamp_esp32p4_gcc/target.cmake      （本 repo）
#    fmp3/arch/riscv_gcc/esp32p4/chip.cmake            （本 repo・B-2 の複製）
#    fmp3/fmp3_core/arch/riscv_gcc/common/arch.cmake   （fmp3_core・無改変）
#  である。fmp3_core は無改変で add_subdirectory する。
#
set(FMP3_TARGET     m5stamp_esp32p4_gcc)
set(FMP3_TARGET_DIR ${A1_P4_REPO}/fmp3/target/${FMP3_TARGET})

#
#  ----------------------------------------------------------------------------
#  段E（2026-08-15）: ボード選択（1 ターゲット + ボードマクロ）
#  ----------------------------------------------------------------------------
#  ESP32-P4 のボードは SoC が同一なので **ターゲットを増やさない**
#  （ボード計画 判断点 iii-b-1 確定。S3 側も esp32s3_devkitc_gcc 1 本で
#   DevKitC-1/CoreS3/M5Stamp-S3 を賄っている前例がある）。
#  ボード差は target 配下の <board>_kit.h だけで表し、ここではその選択を
#  ボードマクロ 1 個へ落とす。
#
#  **既定は m5stamp_esp32p4**＝段1〜段4 の経路は 1 バイトも変わらない。
#  未知の名前は fail-closed（黙って既定へ落とさない）。
#
#  段T1（2026-08-15）: Tab5 を追加（3 枚目）。同じく kit.h 1 本だけの差である。
#
set(A1_P4_BOARD "m5stamp_esp32p4" CACHE STRING
    "ESP32-P4 board: m5stamp_esp32p4 | unit_poe_p4 | tab5")
if(A1_P4_BOARD STREQUAL "m5stamp_esp32p4")
    set(FMP3_BOARD M5STAMP_ESP32P4)
elseif(A1_P4_BOARD STREQUAL "unit_poe_p4")
    set(FMP3_BOARD UNIT_POE_P4)
elseif(A1_P4_BOARD STREQUAL "tab5")
    set(FMP3_BOARD M5STACK_TAB5)
else()
    message(FATAL_ERROR
        "A1_P4_BOARD は m5stamp_esp32p4 / unit_poe_p4 / tab5 のみ（指定=${A1_P4_BOARD}）")
endif()

#
#  ----------------------------------------------------------------------------
#  段4（2026-08-14）: seam（実 ESP-IDF 2nd-stage bootloader → FMP3 直行）
#  ----------------------------------------------------------------------------
#  -DA1_P4_SEAM=ON のとき、
#    (1) リンカスクリプトを flash XIP 版（esp32p4_xip.ld）へ差し替え、
#    (2) app_desc スタブ（esp/boot/seam_p4_appdesc.c）をリンクし、
#    (3) ELF から esp_image（xip/app_xip.bin）を作って、bootloader が課す条件を
#        **焼く前に**検査する（cmake/a1_p4_seam_image.sh・fail-closed）。
#  既定は OFF＝段1〜段3（方式(a)）の経路は 1 バイトも変わらない。
#
option(A1_P4_SEAM
    "Build the ESP32-P4 seam image (esp_image booted by the real ESP-IDF 2nd-stage bootloader)"
    OFF)

if(A1_P4_SEAM)
    #  リンカスクリプト（target.cmake が A1_P4_LDSCRIPT を優先して読む）
    set(A1_P4_LDSCRIPT ${A1_P4_REPO}/fmp3/target/${FMP3_TARGET}/esp32p4_xip.ld)

    #
    #  `esp32p4_xip.ld` は MEMORY と SECTIONS から
    #    INCLUDE p4_mem_high.ld / INCLUDE p4_bss_high.ld
    #  を読む。ld はこれを -L の探索路から見つける。
    #
    #  **探索路は「1 本だけ」にする**——同名ファイルを 2 箇所に置いて
    #  `-L` の順序で勝たせる形にすると、順序が入れ替わった瞬間に
    #  「空の断片が採用され、リンクが RAM 溢れで落ちる」になる。
    #  **どちらを使うかは変数 1 個で決める。**
    #  （実際に一度、順序に頼る形にして踏んだ: target 側の -L が先に積まれ、
    #    seam-eth でも空版が採用されて `region RAM overflowed by 69856` になった。）
    #
    set(A1_P4_LDFRAG_DIR ${A1_P4_REPO}/fmp3/target/${FMP3_TARGET})

    #  既定アプリは tools/fmp_app（バナー＋各 PE の周期 syslog）。
    #  sample1 は対話駆動で serial RX 未実装の P4 では動かない（段1 §5-3(i)）。
    if(NOT DEFINED A1_P4_APP)
        set(A1_P4_APP    fmp_app)
        set(A1_P4_APPDIR tools)
    endif()

    #  ソースの絶対パスを .rodata へ焼かない（Xtensa 側と同じ作法）。
    #  seam イメージは preset 経由で sha256 を記録するので、綴り非依存にしておく。
    list(APPEND FMP3_COMPILE_OPTIONS -fmacro-prefix-map=${A1_P4_REPO}/=)

    #
    #  段6（2026-08-15）: core1（HP core1 / hart1 / PRC2）を起こす主体。
    #
    #  方式(a) では IDF アプリ側（fmp_loader.c:38-41）がやっていた。seam には
    #  その IDF アプリが無いので、FMP3 側で行う。実体は esp/boot/seam_p4_core1.c、
    #  呼び出しは target_mprc_initialize()（S3 seam と同じ作法。svn 取込み層への
    #  申告つき乖離＝fmp3/target/m5stamp_esp32p4_gcc/IMPORT_PROVENANCE.md §2）。
    #
    #  **OFF にできるようにしてある**のは、段6 の positive control のためである
    #  ——「Processor 2 start. が出た」を「起床コードのおかげ」と主張するには、
    #  起床コードを切った版で**出ないこと**を実演しなければならない（AC S6-1d）。
    #
    option(A1_P4_SEAM_CORE1
        "Start the ESP32-P4 core1 (PRC2) from FMP3's target_mprc_initialize (seam only)"
        ON)
endif()

#
#  プロセッサ数。
#
#  方式(a)（段2/段3）は svn の build_fmp3_lib.sh:44 が PRC_NUM=2 を渡しており、
#  P4 実機の 52 件 PASS はその条件で採られている。よって既定 2。
#
#  seam は段4/段5 の間だけ既定 1 だった（core1 を起こす主体が無かったため）。
#  **段6（2026-08-15）で主体を作った**ので、seam も既定 2 へ戻す
#  ＝preset seam-p4-smp は名前どおり SMP（2 コア）を建てる。
#  1 コアで建てたいときは -DA1_P4_PRC_NUM=1 を明示する（段5 の実測はこれで再現できる）。
#
if(NOT DEFINED A1_P4_PRC_NUM)
    set(A1_P4_PRC_NUM 2)
endif()
#
#  fail-closed は**性質を変えずに条件だけ狭めた**: 「seam かつ PRC>=2 かつ
#  **起床コードが入っていない**」は依然として止まる。起きてこない slave を
#  master が待つ形（barrier_sync で無言のハング）を黙って作らないため。
#
if(A1_P4_SEAM AND A1_P4_PRC_NUM GREATER 1
        AND NOT A1_P4_SEAM_CORE1 AND NOT A1_P4_SEAM_ALLOW_PRC2)
    message(FATAL_ERROR
        "A1_P4_SEAM=ON かつ A1_P4_PRC_NUM=${A1_P4_PRC_NUM} かつ A1_P4_SEAM_CORE1=OFF は成立しない。\n"
        "  seam で core1 を起こすのは esp/boot/seam_p4_core1.c（段6）であり、\n"
        "  それを切ると起きてこない slave を master が待つ形になる。\n"
        "  診断目的で敢えてその状態を作るなら -DA1_P4_SEAM_ALLOW_PRC2=ON。")
endif()
set(FMP3_PRC_NUM ${A1_P4_PRC_NUM})

#
#  アプリ。
#
#  既定は fmp3_core の sample1。**ただし P4 では PRC_NUM=1 でしか建たない**——
#  sample/sample1.c:321-342 が TOPPERS_SUPPORT_RAS_INT（include/kernel.h:87 で
#  常に定義される）の下で `inthd_no[]` に TNUM_PRCID 個の INTNO を並べるのに対し、
#  P4 の target_test.h は **INTNO1 しか定義していない**（:61。CLIC 外部線 17 の
#  1 本だけ。16 は USB-Serial/JTAG が使う）。よって PRC_NUM>=2 では
#  `'INTNO2' undeclared` でコンパイルが止まる（段1 で実測）。
#  svn 側も同じ理由で sample1 を使っておらず、既定アプリを target 配下の
#  tools/fmp_app へ差し替えている（build_fmp3_lib.sh:20-22 のコメントが
#  「sample1 は対話駆動で serial RX 未実装では動かないため差し替え」と述べる）。
#  その tools/ は段2 の担当なので、段1 では取り込んでいない。
#
#  -DA1_P4_APP=<name> で fmp3_core/test/<name>.c へ差し替える（段2/3 の下地）。
#  テストは check_* ヘルパ（test/test_lib.c）を必要とするので併せてリンクする。
#
#  段2 で追加（2026-08-14）: アプリの置き場所を選べるようにした。
#    A1_P4_APPDIR=test     （既定）… fmp3_core/test/<name>.c ＋ test_svc.c
#    A1_P4_APPDIR=test_ovr … fmp3/test_ovr/<name>.c ＋ test_svc.c（C-3 項目2・2026-08-15）
#    A1_P4_APPDIR=tools    … fmp3/target/m5stamp_esp32p4_gcc/tools/<name>/<name>.c
#                            （svn から取り込んだ fmp_app 等。test_svc は足さない）
#    A1_P4_APPDIR=probe    … esp/p4probe/app/<name>/<name>.c（実機 probe。2026-08-15）
if(NOT DEFINED A1_P4_APPDIR)
    set(A1_P4_APPDIR test)
endif()

set(_a1_p4_want_test_svc OFF)
if(DEFINED A1_P4_APP)
    if(A1_P4_APPDIR STREQUAL "eth")
        #
        #  段E（2026-08-15）: Ethernet アプリ（esp/eth/app/<name>/<name>.{c,cfg}）。
        #  実体の配線は下の A1_P4_ETH ブロック。
        #
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/eth/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "shim")
        #
        #  C-1（2026-08-15）: `esp/shim` 直下のアプリ（CLIC 割込み確保シムの probe）。
        #  実体の配線は下の A1_P4_CLIC_INTR ブロック。
        #
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/shim/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "disp")
        #  段v-2 フェーズB（2026-08-16）: Tab5 表示の probe。
        #  実体は esp/p4disp/app/<name>/<name>.c（+ .cfg）。
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/p4disp/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "gfx")
        #  段T5（2026-08-16）: Tab5 の M5GFX 統合の probe。
        #  実体は esp/p4gfx/app/<name>/<name>.c（+ .cfg）。
        #  配線は下の A1_P4_M5GFX ブロック。
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/p4gfx/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "touch")
        #  段T6（2026-08-18）: Tab5 のタッチの probe。
        #  実体は esp/p4touch/app/<name>/<name>.c（+ .cfg）。
        #  配線は下の A1_P4_TOUCH ブロック。
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/p4touch/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "m5u")
        #  段T7（2026-08-18）: Tab5 の M5Unified API（M5.begin/Display/Touch）の probe。
        #  実体は esp/p4m5u/app/<name>/<name>.c（+ .cfg）。
        #  配線は下の A1_P4_M5UNIFIED ブロック。
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/p4m5u/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "demo_tab5")
        #  Tab5 sample1 展示デモ（2026-11-16）。実体は esp/demo_tab5/app/<name>/<name>.c（+ .cfg）。
        #  配線は下の A1_P4_TAB5_DEMO ブロック。
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/demo_tab5/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "sdio")
        #  段 7a（2026-08-16）: C6 への SDIO トランスポートの probe。
        #  実体は esp/p4sdio/app/<name>/<name>.c（+ .cfg）。
        #  配線は下の A1_P4_SDIO ブロック。
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/p4sdio/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "hosted")
        #  段 7b（2026-08-16）: esp-hosted vtable 経由の probe。
        #  実体は esp/p4hosted/app/<name>/<name>.c（+ .cfg）。
        #  配線は下の A1_P4_HOSTED ブロック。
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/p4hosted/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "probe")
        #
        #  C-3 項目2 深掘り（2026-08-15）: `esp/p4probe/app/<name>/` の実機 probe。
        #  シム（A1_P4_CLIC_INTR）も Ethernet も要らない、素のカーネルだけで
        #  レジスタと発火数を測るための置き場。`shim`/`eth` と違って
        #  追加のライブラリを一切引かないので、ゲートも要らない。
        #  test_svc.c は足さない（check_* を使わない＝試験の複雑さと切り離す）。
        #
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/esp/p4probe/app/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "tools")
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/fmp3/target/${FMP3_TARGET}/tools/${A1_P4_APP})
    elseif(A1_P4_APPDIR STREQUAL "test_ovr")
        #
        #  C-3 項目2（2026-08-15）: `fmp3/test_ovr/`（S3/LX6 の Xtensa 版共通テスト
        #  上書き集。syslog+banner のみに絞った test_common1.cfg 等）配下のテストを
        #  P4 でも建てられるようにする。test_svc.c を要求する点は A1_P4_APPDIR=test
        #  と同じ（check_point 等の実体）。test_ovr のテスト（test_ipmmask 等）は
        #  自己完結しており fmp3_core/test への追加 include path は不要（実測で確認、
        #  非公開作業記録/20260815-c3-smallitems/item2-p4-test-ipmmask.md）。
        #
        set(_a1_p4_want_test_svc ON)
        set(_a1_p4_test_ovr ON)
        set(FMP3_APPLNAME ${A1_P4_APP})
        set(FMP3_APPLDIR  ${A1_P4_REPO}/fmp3/test_ovr)
    elseif(A1_P4_APPDIR STREQUAL "test")
        set(_a1_p4_want_test_svc ON)
        #
        #  test_cpuexc[N] は専用 .cfg を持たず共通の test_cpuexc.cfg を使う
        #  （svn run_fmp_test.sh:22-23 の FMP_CFG、classic の `-c`）。
        #  fmp3_core は .c と .cfg を必ず ${FMP3_APPLDIR}/${FMP3_APPLNAME}.{c,cfg} の
        #  対で引く（CMakeLists.txt:234, :683）ので、名前をずらす口が無い。
        #  fmp3_core は submodule なので書き込めない。
        #  ⇒ build ツリーに <name>.c（実体の複製）と <name>.cfg（共通 cfg の複製）を
        #     並べた小さなディレクトリを作り、そこを APPLDIR にする。
        #     ソースの複製で __FILE__ のパスは変わるが、**ファイル名は変わらない**
        #     （test_cpuexc3.c のまま）ので、アサート出力の読み方は変わらない。
        if(A1_P4_APP MATCHES "^test_cpuexc[0-9]+$")
            set(_a1_p4_gen ${CMAKE_BINARY_DIR}/p4_app)
            configure_file(${A1_P4_REPO}/fmp3/fmp3_core/test/${A1_P4_APP}.c
                           ${_a1_p4_gen}/${A1_P4_APP}.c COPYONLY)
            configure_file(${A1_P4_REPO}/fmp3/fmp3_core/test/test_cpuexc.cfg
                           ${_a1_p4_gen}/${A1_P4_APP}.cfg COPYONLY)
            set(FMP3_APPLNAME ${A1_P4_APP})
            set(FMP3_APPLDIR  ${_a1_p4_gen})
            #  複製先には test_common.h 等が無いので、本体側も探索路に入れる
            list(APPEND FMP3_INCLUDE_DIRS ${A1_P4_REPO}/fmp3/fmp3_core/test)
        else()
            set(FMP3_APPLNAME ${A1_P4_APP})
            set(FMP3_APPLDIR  ${A1_P4_REPO}/fmp3/fmp3_core/test)
        endif()
    else()
        message(FATAL_ERROR "A1_P4_APPDIR は test / test_ovr / tools / eth / shim / probe / disp / gfx / touch / m5u / demo_tab5 / sdio / hosted のみ（指定=${A1_P4_APPDIR}）")
    endif()
endif()

#
#  ----------------------------------------------------------------------------
#  段E（2026-08-15）: Ethernet（内蔵 EMAC ＋ IP101GRI）を FMP3 側へ配線する
#  ----------------------------------------------------------------------------
#  受け皿は esp/eth/（出典と sha256 は esp/eth/IMPORT_PROVENANCE.md、
#  configure 時の乖離検査は cmake/a1_p4_eth_import_audit.sh）。
#
#  【分担】
#    - lwIP 本体           … esp/boot/build_lwip_lib_espidf_esp32p4.sh（liblwip.a）
#    - IDF の esp_eth      … esp/eth/build_eth_lib_espidf_esp32p4.sh（libeth.a）
#    - FMP3 ネイティブ部   … **ここ**（kernel_cfg.h を参照するので FMP3 側でコンパイルする）
#    - 最終リンク（--wrap）… esp/eth/build_eth_app_p4.sh（IDF 側）
#
#  既定は OFF＝段1〜段4 の経路は 1 バイトも変わらない。
#
option(A1_P4_ETH "Wire the Ethernet (EMAC + IP101GRI) glue into the FMP3 build (stage E)" OFF)

if(A1_P4_ETH)
    if(NOT A1_P4_METHOD_A)
        message(FATAL_ERROR
            "A1_P4_ETH=ON は方式(a)（A1_P4_METHOD_A=ON）でだけ成立する。\n"
            "  eth シムの --wrap 16 記号のうち 12 記号は、g_fmp3_active が偽の間\n"
            "  __real_*（＝実 FreeRTOS 実装）へ委譲する。seam には FreeRTOS が無い。\n"
            "  seam 版は独立した後続段（AC §0）。")
    endif()

    #  取り込みの乖離検査（fail-closed）
    execute_process(
        COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_eth_import_audit.sh
        RESULT_VARIABLE _a1_p4_eth_rc
        OUTPUT_VARIABLE _a1_p4_eth_out
        ERROR_VARIABLE  _a1_p4_eth_err)
    if(NOT _a1_p4_eth_rc EQUAL 0)
        message(FATAL_ERROR
            "esp/eth/ の取り込み監査に失敗した（rc=${_a1_p4_eth_rc}）。\n"
            "${_a1_p4_eth_out}${_a1_p4_eth_err}")
    endif()
    string(STRIP "${_a1_p4_eth_out}" _a1_p4_eth_out)
    message(STATUS "${_a1_p4_eth_out}")

    set(_eth ${A1_P4_REPO}/esp/eth)

    #
    #  探索路の順序が意味を持つ（ここを間違えると --wrap が空振りする）:
    #    1. os/shim_include   … FreeRTOS の**型とマクロだけ**。IDF の本物より先に見せる
    #    2. 本 repo の eth 各ディレクトリ
    #    3. lwIP のヘッダ（port が先・本体が後）
    #    4. IDF のヘッダ … **-idirafter**（下で追加）。FMP3 と shim を必ず先に解決させる
    #
    list(APPEND FMP3_INCLUDE_DIRS
        ${_eth}/os/shim_include
        ${_eth}/os
        ${_eth}/net
        ${_eth}/app
        ${_eth}/lwip_port
        ${_eth}/lwip_port/include
        ${A1_P4_REPO}/esp-idf/components/lwip/lwip/src/include
    )

    #  IDF の -I を既存の IDF ビルドから採取する（手で書き写さない。理由は台本の冒頭）
    execute_process(
        COMMAND bash ${_eth}/idf_incflags_esp32p4.sh
        RESULT_VARIABLE _a1_p4_inc_rc
        OUTPUT_VARIABLE _a1_p4_inc_out
        ERROR_VARIABLE  _a1_p4_inc_err)
    if(NOT _a1_p4_inc_rc EQUAL 0)
        message(FATAL_ERROR
            "IDF の -I を採取できない（rc=${_a1_p4_inc_rc}）。\n"
            "  先に fmp_loader を 1 回ビルドすること。\n${_a1_p4_inc_err}")
    endif()
    string(REPLACE "\n" ";" _a1_p4_inc_list "${_a1_p4_inc_out}")
    set(_a1_p4_ndirafter 0)
    foreach(_d IN LISTS _a1_p4_inc_list)
        if(NOT "${_d}" STREQUAL "")
            list(APPEND FMP3_COMPILE_OPTIONS -idirafter${_d})
            math(EXPR _a1_p4_ndirafter "${_a1_p4_ndirafter}+1")
        endif()
    endforeach()
    message(STATUS "a1-p4-eth: IDF include dirs (-idirafter) = ${_a1_p4_ndirafter}")

    #
    #  `--wrap` の 16 記号（移植元 `_build_eth_common.sh:75-81` と**同一・同順**）。
    #  ここ（FMP3 側の内部リンク）と IDF 側の最終リンクの**両方**に要る
    #  （移植元も :340 と :401 の 2 箇所で同じものを渡している）。
    #
    #  FMP3 側でも要る理由: `--wrap=X` を付けないと `eth_os_fmp3.c` の
    #  `__real_X` が未定義のままリンクが落ちる（2026-08-15 実測）。付けると
    #  `__real_X` は `X` へ解決され、`idf_link_stubs.c` の weak スタブが受ける。
    #  実体は IDF 側の最終リンクで本物（libfreertos.a 等）に差し替わる。
    #
    set(A1_P4_ETH_WRAP_SYMS
        xTaskCreatePinnedToCore vTaskDelay vTaskDelete
        vTaskGenericNotifyGiveFromISR ulTaskGenericNotifyTake
        xQueueCreateMutex xQueueSemaphoreTake xQueueGenericSend vQueueDelete
        esp_intr_alloc esp_intr_enable esp_intr_free
        esp_timer_create esp_timer_start_periodic esp_timer_stop esp_timer_delete)
    foreach(_w IN LISTS A1_P4_ETH_WRAP_SYMS)
        list(APPEND FMP3_LINK_OPTIONS -Wl,--wrap=${_w})
    endforeach()

    #
    #  アプリのビルド時定数（相手先サーバ等）。指定が無ければ**何も定義しない**
    #  ——アプリ側の `#ifndef` 既定（"0.0.0.0"＝スキップの番兵）がそのまま効く。
    #  文字列のものはここで引用符を付ける（シェル側で二重にエスケープしない）。
    #
    foreach(_k NET_SERVER_IP NET_HTTP_PATH NET_PING_EXTRA_IP)
        if(DEFINED A1_P4_${_k} AND NOT "${A1_P4_${_k}}" STREQUAL "")
            list(APPEND FMP3_COMPILE_DEFS ${_k}="${A1_P4_${_k}}")
        endif()
    endforeach()
    foreach(_k NET_SERVER_UDP_PORT NET_SERVER_TCP_PORT NET_HTTP_PORT)
        if(DEFINED A1_P4_${_k} AND NOT "${A1_P4_${_k}}" STREQUAL "")
            list(APPEND FMP3_COMPILE_DEFS ${_k}=${A1_P4_${_k}})
        endif()
    endforeach()

    #  FMP3 ネイティブ部（kernel_cfg.h を参照するので、ここでコンパイルする）
    set(A1_P4_ETH_SOURCES
        ${_eth}/os/eth_os_fmp3.c
        ${_eth}/os/fmp3_eth_pools.c
        ${_eth}/lwip_port/sys_arch.c
        ${_eth}/lwip_port/fmp3_lwip_pools.c
        ${_eth}/net/netif_esp_eth.c
        ${_eth}/app/eth_conn_common.c
        ${_eth}/app/net_probe_tests.c
        ${_eth}/app/${A1_P4_APP}/idf_link_stubs.c
    )
endif()

#
#  ----------------------------------------------------------------------------
#  方式(a)（段2）: libfmp3.a を作って ESP-IDF アプリ fmp_loader へリンクする
#  ----------------------------------------------------------------------------
#  -DA1_P4_METHOD_A=ON のときだけ、上流 build_fmp3_lib.sh と同じ 2 つの調整を入れる:
#
#    (i)  -fno-function-sections（上流 build_fmp3_lib.sh:59 の
#         `make SECTION_OPTS=-fno-function-sections`）
#         obj 毎に単一 .text にする。後段の objcopy が .text→.iram1.fmptext を
#         **1 回の改名で**済ませられるようにするため。
#    (ii) TOPPERS_OMIT_BSS_INIT / TOPPERS_OMIT_DATA_INIT（上流 :47）
#         .data/.bss は IDF の起動が初期化するので start.S の自前初期化を抑止する。
#
#  この 2 つが入っていないバイナリを方式(a) で焼くと、
#  (i) 欠落 → IDF の .flash.text と flash MMU 窓の overlap、
#  (ii) 欠落 → IDF が初期化した .data を FMP3 が二度目に潰す、
#  という**リンクは通るが実機で壊れる**型の失敗になる。既定は OFF（段1 と同じ）。
#
option(A1_P4_METHOD_A
    "Build for method (a): produce libfmp3.a to be linked into the ESP-IDF fmp_loader app"
    OFF)
if(A1_P4_METHOD_A)
    set(FMP3_P4_SECTION_OPTS -fno-function-sections)
    list(APPEND FMP3_COMPILE_DEFS TOPPERS_OMIT_BSS_INIT TOPPERS_OMIT_DATA_INIT)
endif()

#
#  ----------------------------------------------------------------------------
#  C-1（2026-08-15）: CLIC 版 ESP-IDF 割込み確保シム（`esp_intr_alloc` 系）
#  ----------------------------------------------------------------------------
#  seam 版 Ethernet（PoE-P4）と Tab5 表示（DSI）の共通前提。実体は
#    esp/shim/esp_shim_intr_clic.c        アロケータ
#    esp/shim/esp_shim_intr_clic_lines.h  線表の単一真実源（.c と .cfg が読む）
#    esp/shim/esp_shim_intr_clic.cfg      スロットの CFG_INT/CRE_ISR
#  判定基準・設計の根拠は 非公開作業記録/20260815-p4-clic-intr-shim/。
#
#  **既定は OFF**＝この option を渡さない preset は 1 バイトも変わらない
#  （構成数はここに書かない＝腐るため。一覧は `python3 scripts/golden_from_presets.py --names`）。
#  cfg も .c もリンクされないので、cfg の ID 採番にも影響しない。
#
#  **seam 専用**である。方式(a)（A1_P4_METHOD_A）には `esp/eth/os/eth_os_fmp3.c` の
#  `__wrap_esp_intr_alloc` という実機 PASS 済みの実装が既にあり、同時に入れると
#  多重定義になる。fail-closed で止める（黙って片方を勝たせない）。
#
option(A1_P4_CLIC_INTR
    "Wire the CLIC esp_intr_alloc shim (esp/shim/esp_shim_intr_clic.c) into the seam build"
    OFF)

if(A1_P4_CLIC_INTR)
    if(A1_P4_METHOD_A)
        message(FATAL_ERROR
            "A1_P4_CLIC_INTR=ON と A1_P4_METHOD_A=ON は同時に指定できない。\n"
            "  方式(a) には esp/eth/os/eth_os_fmp3.c の __wrap_esp_intr_alloc が既に在り、\n"
            "  本シムと同じ記号（esp_intr_alloc/_enable/_free）を提供するため多重定義になる。")
    endif()
    if(A1_P4_ETH)
        message(FATAL_ERROR
            "A1_P4_CLIC_INTR=ON と A1_P4_ETH=ON は同時に指定できない（同上の多重定義）。")
    endif()
    #  cfg1_out.c / kernel_cfg.c から esp_shim_intr_clic_lines.h を引けるようにする。
    #  **add_subdirectory の前**でなければ効かない。
    list(APPEND FMP3_INCLUDE_DIRS ${A1_P4_REPO}/esp/shim)

    #
    #  割込み**ソース**番号の照合（cmake/a1_p4_intr_source_audit.sh・fail-closed）。
    #  seam は IDF をリンクしないので `ETS_*_INTR_SOURCE` を直値で持つしかなく、
    #  IDF の版が上がって enum が 1 行ずれると「リンクは通り、実機で割込みが
    #  来ないだけ」という最も見つけにくい形で壊れる。configure で毎回照合する。
    #  esp-idf submodule を要求するので、**シムを使う構成のときだけ**走らせる。
    #
    execute_process(
        COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_intr_source_audit.sh
        RESULT_VARIABLE _a1_p4_src_rc
        OUTPUT_VARIABLE _a1_p4_src_out
        ERROR_VARIABLE  _a1_p4_src_err)
    if(NOT _a1_p4_src_rc EQUAL 0)
        message(FATAL_ERROR
            "割込みソース番号の照合に失敗した（rc=${_a1_p4_src_rc}）。\n"
            "${_a1_p4_src_out}${_a1_p4_src_err}")
    endif()
    string(REGEX MATCH "\\[p4-intr-source-audit\\] OK:[^\n]*" _a1_p4_src_ok "${_a1_p4_src_out}")
    message(STATUS "${_a1_p4_src_ok}")
endif()

#
#  probe アプリ（A1_P4_APPDIR=shim）は本シムの記号と cfg を要求する。
#  片方だけ指定すると「リンクは通らない」か「cfg に CFG_INT が無い線を
#  ena_int しようとして E_OBJ を出す」になるので、configure で止める。
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "shim" AND NOT A1_P4_CLIC_INTR)
    message(FATAL_ERROR
        "A1_P4_APPDIR=shim は -DA1_P4_CLIC_INTR=ON を必要とする"
        "（アプリの cfg が esp_shim_intr_clic.cfg を INCLUDE し、"
        ".c が esp_intr_alloc() を呼ぶため）。")
endif()

#
#  ----------------------------------------------------------------------------
#  段 E-seam（2026-08-15）: seam 版 Ethernet（FreeRTOS 非リンク・PRC=2・360MHz）
#  ----------------------------------------------------------------------------
#  判定基準・設計の根拠は `非公開作業記録/20260815-p4-seam-eth/AC.md`。
#
#  【方式(a)（A1_P4_ETH）との違い】
#    方式(a): ESP-IDF アプリ fmp_loader を殻にし、IDF 一式（FreeRTOS・heap・
#             esp_system・gpio ドライバ・クロック木）が既にリンクされている
#             ところへ libfmp3.a を載せる。`--wrap` 16 記号のうち 12 記号は
#             `g_fmp3_active` が偽の間 `__real_*`＝実 FreeRTOS へ委譲する。
#    seam    : IDF は 1 本もリンクしない。bootloader → FMP3 直行。
#             ⇒ (1) `__real_*` の委譲先を fail-closed スタブで塞ぐ
#                (2) `esp_intr_*` は `--wrap` から**外し**、C-1 の CLIC シムに
#                    直接受けさせる（seam の --wrap は 13 記号）
#                (3) IDF システム層 28 記号を `esp/p4shim/` で自前供給する
#
#  既定は OFF＝この option を渡さない preset は 1 バイトも変わらない
#  （構成数はここに書かない＝腐るため。一覧は `python3 scripts/golden_from_presets.py --names`）。
#
option(A1_P4_SEAM_ETH
    "Wire the Ethernet (EMAC + IP101GRI + lwIP) into the seam build (stage E-seam)"
    OFF)

if(A1_P4_SEAM_ETH)
    #  ---- fail-closed（黙って片方を勝たせない）----
    if(A1_P4_METHOD_A)
        message(FATAL_ERROR
            "A1_P4_SEAM_ETH=ON と A1_P4_METHOD_A=ON は同時に指定できない。\n"
            "  方式(a) 版の Ethernet は A1_P4_ETH=ON である（段E）。")
    endif()
    if(A1_P4_ETH)
        message(FATAL_ERROR
            "A1_P4_SEAM_ETH=ON と A1_P4_ETH=ON は同時に指定できない。\n"
            "  A1_P4_ETH は方式(a) 専用（--wrap 16 記号・__real_* が実 FreeRTOS へ委譲）。")
    endif()
    if(NOT A1_P4_SEAM)
        message(FATAL_ERROR
            "A1_P4_SEAM_ETH=ON は -DA1_P4_SEAM=ON を必要とする（seam イメージを作る段）。")
    endif()
    if(NOT A1_P4_CLIC_INTR)
        message(FATAL_ERROR
            "A1_P4_SEAM_ETH=ON は -DA1_P4_CLIC_INTR=ON を必要とする。\n"
            "  seam では esp_intr_alloc/_enable/_free を --wrap しない＝\n"
            "  libeth.a の参照を C-1 の CLIC シム（esp/shim/esp_shim_intr_clic.c）が\n"
            "  受ける設計であり、シムが無いとリンクが通らない。")
    endif()

    #  取り込みの乖離検査（方式(a) と同じ台本・fail-closed）
    execute_process(
        COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_eth_import_audit.sh
        RESULT_VARIABLE _a1_p4_seth_rc
        OUTPUT_VARIABLE _a1_p4_seth_out
        ERROR_VARIABLE  _a1_p4_seth_err)
    if(NOT _a1_p4_seth_rc EQUAL 0)
        message(FATAL_ERROR
            "esp/eth/ の取り込み監査に失敗した（rc=${_a1_p4_seth_rc}）。\n"
            "${_a1_p4_seth_out}${_a1_p4_seth_err}")
    endif()
    string(STRIP "${_a1_p4_seth_out}" _a1_p4_seth_out)
    message(STATUS "${_a1_p4_seth_out}")

    set(_eth ${A1_P4_REPO}/esp/eth)

    #
    #  探索路（方式(a) と同順。ここを間違えると `--wrap` が空振りする）:
    #    1. os/shim_include   … FreeRTOS の**型とマクロだけ**。IDF の本物より先
    #    2. 本 repo の eth 各ディレクトリ ＋ p4shim
    #    3. lwIP のヘッダ（port が先・本体が後）
    #    4. IDF のヘッダ … **-idirafter**（下で追加）
    #
    list(APPEND FMP3_INCLUDE_DIRS
        ${_eth}/os/shim_include
        ${_eth}/os
        ${_eth}/net
        ${_eth}/app
        ${_eth}/lwip_port
        ${_eth}/lwip_port/include
        ${A1_P4_REPO}/esp-idf/components/lwip/lwip/src/include
        ${A1_P4_REPO}/esp/p4shim
        ${A1_P4_REPO}/esp/shim
    )

    #  IDF の -I を既存の IDF ビルドから採取する（手で書き写さない）
    execute_process(
        COMMAND bash ${_eth}/idf_incflags_esp32p4.sh
        RESULT_VARIABLE _a1_p4_sinc_rc
        OUTPUT_VARIABLE _a1_p4_sinc_out
        ERROR_VARIABLE  _a1_p4_sinc_err)
    if(NOT _a1_p4_sinc_rc EQUAL 0)
        message(FATAL_ERROR
            "IDF の -I を採取できない（rc=${_a1_p4_sinc_rc}）。\n"
            "  先に fmp_loader を 1 回ビルドすること。\n${_a1_p4_sinc_err}")
    endif()
    string(REPLACE "\n" ";" _a1_p4_sinc_list "${_a1_p4_sinc_out}")
    set(_a1_p4_snda 0)
    foreach(_d IN LISTS _a1_p4_sinc_list)
        if(NOT "${_d}" STREQUAL "")
            list(APPEND FMP3_COMPILE_OPTIONS -idirafter${_d})
            math(EXPR _a1_p4_snda "${_a1_p4_snda}+1")
        endif()
    endforeach()
    message(STATUS "a1-p4-seam-eth: IDF include dirs (-idirafter) = ${_a1_p4_snda}")

    #
    #  `--wrap` **13 記号**（方式(a) の 16 記号から `esp_intr_*` 3 本を引いたもの）。
    #  引く理由（AC §1-3）: 引かないと `libeth.a` の `esp_intr_alloc` 参照が
    #  `eth_os_fmp3.c` の `__wrap_esp_intr_alloc`（線 46 直書き）へ行ってしまい、
    #  **C-1 の CLIC シムが実利用者を得られない**。引くと素の
    #  `esp_intr_alloc` へ向き、シムが受ける。
    #  一覧は下の監査台本と機械照合する（二重管理の検出）。
    #
    set(A1_P4_SEAM_ETH_WRAP_SYMS
        xTaskCreatePinnedToCore vTaskDelay vTaskDelete
        vTaskGenericNotifyGiveFromISR ulTaskGenericNotifyTake
        xQueueCreateMutex xQueueSemaphoreTake xQueueGenericSend vQueueDelete
        esp_timer_create esp_timer_start_periodic esp_timer_stop esp_timer_delete)
    foreach(_w IN LISTS A1_P4_SEAM_ETH_WRAP_SYMS)
        list(APPEND FMP3_LINK_OPTIONS -Wl,--wrap=${_w})
    endforeach()

    #
    #  リンカスクリプト（ESP-IDF only。submodule から直接引く）:
    #    esp32p4.peripherals.ld … EMAC_MAC/EMAC_DMA/EMAC_PTP/HP_SYSTEM/
    #                             HP_SYS_CLKRST/LP_AON_CLKRST/GPIO/IO_MUX の番地
    #    esp32p4.rom.ld         … ets_delay_us / gpio_matrix_in|out /
    #                             Cache_WriteBack_Addr / Cache_Invalidate_Addr
    #    esp32p4.rom.api.ld     … 上の別名（esp_rom_delay_us 等）。rom.ld と対で要る
    #  **rom.libc/newlib/rvfp は入れない**——FMP3 はツールチェーンの newlib を
    #  使っており、ROM 側へ横取りさせると別問題を作る（ここは意図的に狭くする）。
    #  `esp32p4.rom.eco5.ld` ではなく `esp32p4.rom.ld` なのは、この個体が
    #  rev v1.3（< v3）だからである（fmp_loader の実ビルドも rom.ld を使う。実測）。
    #
    #
    #  リンカスクリプトの断片を**実体版へ切り替える**（探索路そのものを差し替える。
    #  順序に頼らない。上の A1_P4_LDFRAG_DIR のコメント参照）。
    #  ここで `esp/p4shim/p4_mem_high.ld`（sram_high の宣言）と
    #  `esp/p4shim/p4_bss_high.ld`（`.bss_high`）が効く。
    #
    set(A1_P4_LDFRAG_DIR ${A1_P4_REPO}/esp/p4shim)

    set(_p4ld_soc ${A1_P4_REPO}/esp-idf/components/soc/esp32p4/ld)
    set(_p4ld_rom ${A1_P4_REPO}/esp-idf/components/esp_rom/esp32p4/ld)
    foreach(_s ${_p4ld_soc}/esp32p4.peripherals.ld
               ${_p4ld_rom}/esp32p4.rom.ld
               ${_p4ld_rom}/esp32p4.rom.api.ld)
        if(NOT EXISTS ${_s})
            message(FATAL_ERROR "リンカスクリプトが無い: ${_s}\n"
                                "  git submodule update --init --recursive を先に。")
        endif()
        list(APPEND FMP3_LINK_OPTIONS -Wl,-T,${_s})
    endforeach()

    #
    #  依存ライブラリ（方式(a) と同じ台本で作る）。
    #  **`--whole-archive` は使わない**——方式(a) がそれを要ったのは
    #  `idf_link_stubs.c` の weak スタブが strong を遮蔽し得たからで、
    #  seam ではそのスタブを**そもそもリンクしない**（下の SOURCES 参照）。
    #
    set(_p4eth_lib  ${A1_P4_REPO}/esp/lib/eth_esp32p4_espidf/libeth.a)
    set(_p4lwip_lib ${A1_P4_REPO}/esp/lib/lwip_esp32p4_espidf/liblwip.a)
    foreach(_l ${_p4eth_lib} ${_p4lwip_lib})
        if(NOT EXISTS ${_l})
            message(FATAL_ERROR
                "依存ライブラリが無い: ${_l}\n"
                "  先に作ること:\n"
                "    bash esp/boot/build_lwip_lib_espidf_esp32p4.sh\n"
                "    bash esp/eth/build_eth_lib_espidf_esp32p4.sh")
        endif()
    endforeach()
    #  `--start-group` で囲むのは、libeth.a と liblwip.a が相互に参照するため
    #  （esp_eth → lwIP の pbuf、netif グルー → 両方）。順序に依存させない。
    list(APPEND FMP3_LINK_LIBS
        -Wl,--start-group ${_p4eth_lib} ${_p4lwip_lib} -Wl,--end-group)

    #
    #  C-1 のスロット cfg を**アプリの cfg より前に**足す。
    #  `esp/eth/app/*/*.cfg`（取込み層）を書き換えずに CFG_INT/CRE_ISR を
    #  入れるための口である（`fmp3_core` は FMP3_CFG_FILES を順に読み、
    #  アプリの .cfg を最後に足す）。
    #
    list(APPEND FMP3_CFG_FILES ${A1_P4_REPO}/esp/shim/esp_shim_intr_clic.cfg)

    #
    #  診断タスク（AC I-6/I-7/I-10/I-12）。判定アプリ（取込み層）を 1 バイトも
    #  変えずに、seam でしか測れないものを出すために cfg を 1 本足す。
    #  **既定 ON**にしてあるのは、これが無いと「動いた」以上のことが
    #  分からないためである。切りたいときは -DA1_P4_SEAM_ETH_DIAG=OFF。
    #
    option(A1_P4_SEAM_ETH_DIAG
        "Add the seam-eth diagnostic task (shim counters / CLIC slot readback)" ON)
    if(A1_P4_SEAM_ETH_DIAG)
        list(APPEND FMP3_CFG_FILES ${A1_P4_REPO}/esp/p4shim/p4shim_diag.cfg)
    endif()

    #
    #  ヒープ。EMAC DMA は 記述子 30 x 64B ＋ バッファ (20+10) x 512B ≒ 18KB を
    #  `heap_caps_aligned_calloc` から取る。**esp_eth はそれを素の `free()` で
    #  返す**（`esp_eth_mac_esp_dma.c:485-491` 実測）ので、確保元は newlib の
    #  ヒープ（target 層の `_sbrk` の静的配列）でなければならない
    #  ——独自アリーナを作ると `free()` で壊れる。
    #
    #  sram_low の残り（`liblwip.a` の .bss 97,664 B を `.bss_high` へ逃がした後）
    #  は約 85KB。64KB を取っても 20KB 余る（実測値は README §ビルドに記録）。
    #  **target 層のファイルは書き換えない**（`#ifndef TARGET_HEAP_SIZE` があるので
    #  -D で足りる）。
    #
    if(NOT DEFINED A1_P4_HEAP_SIZE)
        set(A1_P4_HEAP_SIZE 65536)
    endif()
    list(APPEND FMP3_COMPILE_DEFS TARGET_HEAP_SIZE=${A1_P4_HEAP_SIZE})


    #  アプリのビルド時定数（方式(a) と同じ扱い）
    foreach(_k NET_SERVER_IP NET_HTTP_PATH NET_PING_EXTRA_IP)
        if(DEFINED A1_P4_${_k} AND NOT "${A1_P4_${_k}}" STREQUAL "")
            list(APPEND FMP3_COMPILE_DEFS ${_k}="${A1_P4_${_k}}")
        endif()
    endforeach()
    foreach(_k NET_SERVER_UDP_PORT NET_SERVER_TCP_PORT NET_HTTP_PORT)
        if(DEFINED A1_P4_${_k} AND NOT "${A1_P4_${_k}}" STREQUAL "")
            list(APPEND FMP3_COMPILE_DEFS ${_k}=${A1_P4_${_k}})
        endif()
    endforeach()

    #
    #  ソース。方式(a) との差は 3 つ:
    #    (1) `app/<name>/idf_link_stubs.c` を**足さない**
    #        （あれは cfg pass3 の内部リンクを通すための weak スタブ集で、
    #          seam は本物の libeth.a/liblwip.a を最初からリンクする。
    #          足すと AC B-5「スタブが最終 ELF に居ない」を自分で壊す）
    #    (2) `esp/eth/esp_event/esp_event_override.c` を足す
    #        （方式(a) では IDF の上書きコンポーネントとして入っていた。
    #          **外すと `esp_eth_start()` が 263 で落ちる**——移植元の実測）
    #    (3) `esp/p4shim/*.c` を足す（IDF システム層 28 記号）
    #        ＋ IDF の `soc/esp32p4/emac_periph.c`（未定義 0 の純データ表）
    #
    set(A1_P4_SEAM_ETH_SOURCES
        ${_eth}/os/eth_os_fmp3.c
        ${_eth}/os/fmp3_eth_pools.c
        ${_eth}/lwip_port/sys_arch.c
        ${_eth}/lwip_port/fmp3_lwip_pools.c
        ${_eth}/net/netif_esp_eth.c
        ${_eth}/app/eth_conn_common.c
        ${_eth}/app/net_probe_tests.c
        ${_eth}/esp_event/esp_event_override.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_misc.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_stubs.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_gpio.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_clk.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_cache.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_mac.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_diag.c
        ${A1_P4_REPO}/esp-idf/components/soc/esp32p4/emac_periph.c
        ${A1_P4_REPO}/esp-idf/components/esp_rom/patches/esp_rom_regi2c_esp32p4.c
    )
endif()

#
#  ----------------------------------------------------------------------------
#  段v-2（2026-08-16）: PSRAM（Tab5 の hex 32MB / 200MHz）を seam で立ち上げる
#  ----------------------------------------------------------------------------
#  判定基準・方式の根拠は `非公開作業記録/20260816-tab5-display-v2/AC.md` §2-1。
#
#  **既定は OFF**＝この option を渡さない preset は 1 バイトも変わらない
#  （構成数はここに書かない＝腐るため。一覧は `python3 scripts/golden_from_presets.py --names`）。
#  引くのは IDF の 8 obj（`esp/lib/psram_esp32p4_espidf/libpsram.a`）だけで、
#  `esp_psram.c`（system layer）と `esp_mmu_map.c` は**引かない**
#  （閉包の実測: 前者まで引くと未定義 約70／後者を切ると 27）。
#
option(A1_P4_PSRAM
    "Bring up the PSRAM (hex 32MB / 200MHz) on the seam build (stage v-2)"
    OFF)

if(A1_P4_PSRAM)
    if(NOT A1_P4_SEAM)
        message(FATAL_ERROR
            "A1_P4_PSRAM=ON は -DA1_P4_SEAM=ON を必要とする（seam 専用）。")
    endif()
    if(A1_P4_METHOD_A OR A1_P4_ETH)
        message(FATAL_ERROR
            "A1_P4_PSRAM=ON と 方式(a)（A1_P4_METHOD_A / A1_P4_ETH）は同時に指定できない。\n"
            "  方式(a) には IDF 本体の esp_psram が居るので多重定義になる。")
    endif()

    set(_p4ps_lib ${A1_P4_REPO}/esp/lib/psram_esp32p4_espidf/libpsram.a)
    if(NOT EXISTS ${_p4ps_lib})
        message(FATAL_ERROR
            "PSRAM の依存ライブラリが無い: ${_p4ps_lib}\n"
            "  先に作ること（供給ビルドを 1 度建ててから）:\n"
            "    export IDF_PATH=${A1_P4_REPO}/esp-idf IDF_TOOLS_PATH=$ENV{HOME}/tools/espressif\n"
            "    . $IDF_PATH/export.sh && (cd ${A1_P4_REPO}/esp/p4supply && idf.py build)\n"
            "    bash ${A1_P4_REPO}/esp/boot/build_psram_lib_espidf_esp32p4.sh")
    endif()

    #  IDF のヘッダ（`esp_private/esp_psram_impl.h`・`hal/*_ll.h`）を引くための
    #  探索路。**-idirafter**（FMP3 のヘッダを先に解決させる。段E と同じ理由）。
    execute_process(
        COMMAND bash ${A1_P4_REPO}/esp/eth/idf_incflags_esp32p4.sh
        RESULT_VARIABLE _a1_p4_psinc_rc
        OUTPUT_VARIABLE _a1_p4_psinc_out
        ERROR_VARIABLE  _a1_p4_psinc_err)
    if(NOT _a1_p4_psinc_rc EQUAL 0)
        message(FATAL_ERROR
            "IDF の -I を採取できない（rc=${_a1_p4_psinc_rc}）。\n"
            "  先に fmp_loader を 1 回ビルドすること。\n${_a1_p4_psinc_err}")
    endif()
    string(REPLACE "\n" ";" _a1_p4_psinc_list "${_a1_p4_psinc_out}")
    foreach(_d IN LISTS _a1_p4_psinc_list)
        if(NOT "${_d}" STREQUAL "")
            list(APPEND FMP3_COMPILE_OPTIONS -idirafter${_d})
        endif()
    endforeach()
    #  `esp_private/esp_psram_impl.h` は esp_psram の **PRIV_INCLUDE_DIRS**
    #  （`device/include`。上の -I 一覧には出てこない）に在る。
    list(APPEND FMP3_COMPILE_OPTIONS
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_psram/include
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_psram/device/include)
    list(APPEND FMP3_INCLUDE_DIRS ${A1_P4_REPO}/esp/p4shim)

    #  シムを PSRAM 版として建てる（MPLL の実装が入れ替わる。`p4shim_clk.c` の
    #  「読むだけ」版は `#if !defined(P4SHIM_PSRAM)` で落ちる）。
    list(APPEND FMP3_COMPILE_DEFS P4SHIM_PSRAM=1)

    #  リンカスクリプト断片を実体版へ（sram_high と IRAM 追加配置）。
    set(A1_P4_LDFRAG_DIR ${A1_P4_REPO}/esp/p4shim)

    #  ROM/peripherals の番地（段E と同じ 3 本。ROM の Cache_* / regi2c と
    #  SPIMEM2/3・MSPI_IOMUX・HP_SYS_CLKRST・EFUSE がここで解決する）
    set(_p4ld_soc ${A1_P4_REPO}/esp-idf/components/soc/esp32p4/ld)
    set(_p4ld_rom ${A1_P4_REPO}/esp-idf/components/esp_rom/esp32p4/ld)
    foreach(_s ${_p4ld_soc}/esp32p4.peripherals.ld
               ${_p4ld_rom}/esp32p4.rom.ld
               ${_p4ld_rom}/esp32p4.rom.api.ld)
        if(NOT EXISTS ${_s})
            message(FATAL_ERROR "リンカスクリプトが無い: ${_s}")
        endif()
        list(APPEND FMP3_LINK_OPTIONS -Wl,-T,${_s})
    endforeach()

    list(APPEND FMP3_LINK_LIBS ${_p4ps_lib})

    set(A1_P4_PSRAM_SOURCES
        ${A1_P4_REPO}/esp/p4shim/p4shim_misc.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_clk.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_cache.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_gpio.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_psram.c
        ${A1_P4_REPO}/esp-idf/components/esp_rom/patches/esp_rom_regi2c_esp32p4.c
    )
endif()

#
#  ----------------------------------------------------------------------------
#  段v-2 フェーズB（2026-08-16）: Tab5 の最小表示（素の esp_lcd・M5GFX 不使用）
#  ----------------------------------------------------------------------------
#  判定基準・方式の根拠は `非公開作業記録/20260816-tab5-display-v2/AC.md` §2-3・§3-2。
#  **既定は OFF**＝この option を渡さない preset は 1 バイトも変わらない
#  （2026-08-18 段P4G で `seam-p4-tab5-gfx` を新設したので、**渡す preset が 1 本ある**。
#   構成数はここに書かない＝腐るため。一覧は `python3 scripts/golden_from_presets.py --names`）。
#
option(A1_TAB5_DISPLAY
    "Bring up the Tab5 MIPI-DSI panel (ST7121) with the plain esp_lcd stack (stage v-2 phase B)"
    OFF)

if(A1_TAB5_DISPLAY)
    #  ---- fail-closed（前提を欠いたまま建てない）----
    if(NOT A1_P4_SEAM)
        message(FATAL_ERROR "A1_TAB5_DISPLAY=ON は -DA1_P4_SEAM=ON を必要とする。")
    endif()
    if(NOT A1_P4_PSRAM)
        message(FATAL_ERROR
            "A1_TAB5_DISPLAY=ON は -DA1_P4_PSRAM=ON を必要とする。\n"
            "  フレームバッファは 720x1280x2 = 1,843,200 B で、内蔵 SRAM に入らない。")
    endif()
    if(NOT A1_P4_CLIC_INTR)
        message(FATAL_ERROR
            "A1_TAB5_DISPLAY=ON は -DA1_P4_CLIC_INTR=ON を必要とする。\n"
            "  DSI は割込みを 2 本使う（ブリッジ＋DW-GDMA）。受け手は C-1 のシムである。")
    endif()
    if(NOT A1_P4_BOARD STREQUAL "tab5")
        message(FATAL_ERROR
            "A1_TAB5_DISPLAY=ON は -DA1_P4_BOARD=tab5 のときだけ意味がある"
            "（指定=${A1_P4_BOARD}）。パネル・拡張器・バックライトはこの板固有である。")
    endif()

    set(_p4dsi_lib ${A1_P4_REPO}/esp/lib/dsi_esp32p4_espidf/libdsi.a)
    if(NOT EXISTS ${_p4dsi_lib})
        message(FATAL_ERROR
            "DSI の依存ライブラリが無い: ${_p4dsi_lib}\n"
            "  先に作ること: bash ${A1_P4_REPO}/esp/p4disp/build_dsi_lib_espidf_esp32p4.sh")
    endif()

    list(APPEND FMP3_COMPILE_DEFS P4DISP_TAB5=1)
    list(APPEND FMP3_INCLUDE_DIRS ${A1_P4_REPO}/esp/p4disp ${A1_P4_REPO}/esp/shim)
    #  esp_lcd の公開ヘッダ（IDF の -I 一覧には dsi/include が入らないので明示）
    list(APPEND FMP3_COMPILE_OPTIONS
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_lcd/include
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_lcd/interface
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_lcd/dsi/include
        #  `esp_lcd_panel_io.h` は `esp_lcd_io_i2c.h` を無条件に include し、
        #  そこから `driver/i2c_types.h` を引く（**型だけ**。i2c ドライバは
        #  リンクしない）。ヘッダの探索路だけ通す。
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_driver_i2c/include
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_driver_spi/include
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_driver_parlio/include
        -idirafter${A1_P4_REPO}/esp-idf/components/esp_driver_i2s/include)

    #  libpsram.a と同じグループへ入れる（cache_hal_get_cache_line_size を
    #  libpsram.a が定義しており、相互参照になるため順序に依存させない）
    #  `-lm` は `roundf`（`mipi_dsi_hal.c` が DPI 分周比の計算で使う）のため。
    list(APPEND FMP3_LINK_LIBS
        -Wl,--start-group ${_p4dsi_lib} ${_p4ps_lib} -Wl,--end-group -lm)

    #
    #  C-1 のスロット cfg を**アプリの cfg より前に**足す（seam-eth と同じ理由）。
    #  これを忘れると `esp_intr_alloc()` は成功するのに `ena_int()` が
    #  **E_OBJ(-41)** で落ち、**割込みが 1 本も来ない**（実機 run1 で踏んだ。
    #  C-1 シムがその場で理由つきの 1 行を出すので原因は即分かった）。
    #
    list(APPEND FMP3_CFG_FILES ${A1_P4_REPO}/esp/shim/esp_shim_intr_clic.cfg)

    set(A1_TAB5_DISPLAY_SOURCES
        ${A1_P4_REPO}/esp/p4disp/dsi_os_fmp3.c
        ${A1_P4_REPO}/esp/p4disp/p4disp_i2c.c
        ${A1_P4_REPO}/esp/p4disp/p4disp_tab5.c
    )
endif()

#
#  probe アプリ（`A1_P4_APPDIR=disp`）は上の配線を要求する。
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "disp" AND NOT A1_TAB5_DISPLAY)
    message(FATAL_ERROR
        "A1_P4_APPDIR=disp は -DA1_TAB5_DISPLAY=ON を必要とする。")
endif()

#
#  ----------------------------------------------------------------------------
#  段 T5（2026-08-16）: Tab5 で M5GFX(LovyanGFX) の描画層を使う
#  ----------------------------------------------------------------------------
#  判定基準・方式の根拠は `非公開作業記録/20260816-tab5-t5-m5gfx/AC.md` §2。
#  **既定は OFF**＝この option を渡さない preset は 1 バイトも変わらない
#  （2026-08-18 段P4G で `seam-p4-tab5-gfx` を新設したので、**渡す preset が 1 本ある**。
#   構成数はここに書かない＝腐るため。一覧は `python3 scripts/golden_from_presets.py --names`）。
#
#  何を足すか（3 つだけ）:
#    (1) C++（`enable_language(CXX)`。**この if の中でだけ**呼ぶ）
#    (2) M5GFX の**描画に要る TU だけ**を別 OBJECT ライブラリで建てる
#        （`platforms/esp32p4/` は**足さない**——上流 `Panel_DSI` は DSI の
#          初期化まで自分で行い、段v-2 の実装と資源が二重になる。AC §2-1 の 4）
#    (3) `esp/p4gfx/` の継ぎ目（`Panel_FrameBufferBase` の派生）
#
option(A1_P4_M5GFX
    "Draw on the Tab5 DSI panel through the M5GFX (LovyanGFX) API (stage T5)"
    OFF)

#
#  どのクラスで描くか（AC §2-3）。既定は `lgfx::LGFX_Device`。
#  ON にすると `M5GFX` クラス（`M5GFX::init(Panel_Device*)`）を使う——
#  **リンク閉包が跳ね上がる**（`M5GFX::init_impl` が vtable 経由で常に
#  到達可能になり、そこから autodetect ＝ NVS・eFuse・I2C・LEDC・Bus_DSI・
#  Panel_LT8912B が引き込まれる）。数えるために在るスイッチである。
#
option(A1_P4_GFX_M5GFX_CLASS
    "Use the M5GFX class itself instead of lgfx::LGFX_Device (measurement switch)"
    OFF)

#
#  negative control（AC H1-n・既定 OFF）: フレームバッファを渡さずに
#  初期化を撃つ構成。「黙って成功にしない」ことの実演にだけ使う。
#
option(A1_P4_GFX_NC_NOFB
    "Negative control: call p4gfx_init() with no frame buffer (must fail)"
    OFF)

#
#  negative control（AC H1-g-pc・既定 OFF）: `esp_cache.h` の探索路を外し、
#  上流のキャッシュ書き戻しの枝が**消えること**を監査が検出できるか試す。
#
option(A1_P4_GFX_NC_NOCACHEWB
    "Negative control: hide esp_cache.h so the upstream write-back branch dies"
    OFF)

if(A1_P4_M5GFX)
    #  ---- fail-closed（前提を欠いたまま建てない）----
    if(NOT A1_TAB5_DISPLAY)
        message(FATAL_ERROR
            "A1_P4_M5GFX=ON は -DA1_TAB5_DISPLAY=ON を必要とする。\n"
            "  M5GFX 側は**描画層だけ**を担当し、DSI の初期化・転送は\n"
            "  段v-2 の esp/p4disp が行う（AC §2-1）。")
    endif()

    set(_p4gfx_root ${A1_P4_REPO}/esp/p4gfx)
    set(_m5gfx_src  ${A1_P4_REPO}/m5/M5GFX/src)
    if(NOT EXISTS ${_m5gfx_src}/M5GFX.h)
        message(FATAL_ERROR
            "M5GFX の submodule が空: ${_m5gfx_src}\n"
            "  git submodule update --init --recursive を先に。")
    endif()

    #
    #  リンカ断片を**実体版へ切り替える**（探索路そのものを差し替える。
    #  順序に頼らない）。段v-2 の `esp/p4shim/` に対し、`.init_array`/`.ctors`
    #  の集約を足したものが `esp/p4gfx/ldfrag/`（理由は同ディレクトリの
    #  `p4_dram_extra.ld` 冒頭）。
    #
    set(A1_P4_LDFRAG_DIR ${_p4gfx_root}/ldfrag)

    #  `esp/p4gfx` のヘッダは C 側（probe アプリ）からも引く
    list(APPEND FMP3_INCLUDE_DIRS ${_p4gfx_root})

    #
    #  IDF のヘッダ探索路（M5GFX が `freertos/FreeRTOS.h`・`driver/gpio.h`・
    #  `soc/*`・`esp_timer.h`・`esp_cache.h`・`esp_heap_caps.h` を引く）。
    #  A1_P4_PSRAM 側と同じ採取器を使う（同じ物を 2 通りの方法で作らない）。
    #
    execute_process(
        COMMAND bash ${A1_P4_REPO}/esp/eth/idf_incflags_esp32p4.sh
        RESULT_VARIABLE _p4gfx_inc_rc
        OUTPUT_VARIABLE _p4gfx_inc_out
        ERROR_VARIABLE  _p4gfx_inc_err)
    if(NOT _p4gfx_inc_rc EQUAL 0)
        message(FATAL_ERROR
            "IDF の -I を採取できない（rc=${_p4gfx_inc_rc}）。\n"
            "  先に fmp_loader を 1 回ビルドすること。\n${_p4gfx_inc_err}")
    endif()
    string(REPLACE "\n" ";" _p4gfx_inc_list "${_p4gfx_inc_out}")
    set(P4GFX_IDF_INC "")
    foreach(_d IN LISTS _p4gfx_inc_list)
        if(NOT "${_d}" STREQUAL "")
            #
            #  H1-g-pc（negative control）: `esp_mm/include`（`esp_cache.h` の在処）
            #  だけを落とす。すると上流 `Panel_FrameBufferBase.cpp:27-44` の
            #  `#if defined(ESP_CACHE_MSYNC_FLAG_DIR_C2M)` が偽になり、
            #  **キャッシュ書き戻しが黙って消える**。監査がそれを捕まえること。
            #
            if(A1_P4_GFX_NC_NOCACHEWB AND "${_d}" MATCHES "components/esp_mm/include$")
                message(STATUS "a1-p4-gfx: **negative control** esp_cache.h の探索路を外した")
            else()
                list(APPEND P4GFX_IDF_INC ${_d})
            endif()
        endif()
    endforeach()

    #
    #  C++ を**ここでだけ**有効化する。`project(... C ASM)` は変えない
    #  ＝ `A1_P4_M5GFX=OFF` の configure は 1 行も動かない。
    #  CMake は `CMAKE_C_COMPILER=riscv32-esp-elf-gcc` から
    #  `riscv32-esp-elf-g++` を自動導出する（S3 側の m5 と同機構）。
    #
    #  **`add_subdirectory(fmp3/fmp3_core)` より前で呼ばなければならない**
    #  （2026-08-16 に踏んだ）。`fmp` 実行ファイルはそのサブディレクトリで
    #  作られ、`.cpp` の obj を足すとリンク言語が CXX へ切り替わる。
    #  ところが**そのディレクトリを処理した時点で CXX が未有効**だと、
    #  CMake は CXX のリンク規則を持たないまま
    #      rule CXX_EXECUTABLE_LINKER__fmp_
    #        command = $PRE_LINK && $POST_BUILD
    #  という**リンク本体の無い規則**を吐く。**エラーは出ない**——
    #  ninja は「Linking CXX executable」と表示して何もせず、後続の
    #  `nm` が「ELF が無い」と言うだけになる（原因から遠い場所で落ちる）。
    #
    enable_language(CXX)

    set(A1_P4_M5GFX_ACTIVE ON)
    message(STATUS "a1-p4-gfx: M5GFX 描画層 ON "
                   "(class=${A1_P4_GFX_M5GFX_CLASS} nc_nofb=${A1_P4_GFX_NC_NOFB} "
                   "nc_nocachewb=${A1_P4_GFX_NC_NOCACHEWB})")
endif()

#
#  probe アプリ（`A1_P4_APPDIR=gfx`）は上の配線を要求する。
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "gfx" AND NOT A1_P4_M5GFX)
    message(FATAL_ERROR
        "A1_P4_APPDIR=gfx は -DA1_P4_M5GFX=ON を必要とする。")
endif()

#
#  ----------------------------------------------------------------------------
#  段T6（2026-08-18）: Tab5 のタッチ（Sitronix ST712x・I2C 0x55）
#  ----------------------------------------------------------------------------
#  判定基準は `非公開作業記録/20260818-tab5-t6-touch/AC.md`。
#
#  **既定は OFF**＝この option を渡さない構成は 1 バイトも変わらない。
#  実装は 1 ファイル（`esp/p4touch/p4touch_st7123.c`）＋ 既存のビットバン I2C への
#  1 関数追加のみで、その追加関数は **`P4TOUCH_TAB5` のプリプロセッサ条件で
#  囲ってある**（AC §5-1）——「リンカが消してくれるはず」に頼らない。
#
#  依存: TP_RST は表示と同じ IO エキスパンダ 0x43 にあり、I2C も同じ
#  ビットバンを使うので `A1_TAB5_DISPLAY=ON` を要求する。
#  probe アプリは画面に依頼文を出すので `A1_P4_M5GFX=ON` も要求する。
#
option(A1_P4_TOUCH
    "Bring up the M5Stack Tab5 touch panel (Sitronix ST712x at I2C 0x55), stage T6"
    OFF)

if(A1_P4_TOUCH)
    if(NOT A1_TAB5_DISPLAY)
        message(FATAL_ERROR
            "A1_P4_TOUCH=ON は -DA1_TAB5_DISPLAY=ON を必要とする。\n"
            "  TP_RST は表示と同じ IO エキスパンダ 0x43 の配下にあり、\n"
            "  I2C も `esp/p4disp/p4disp_i2c.c` を共用する。")
    endif()
    if(NOT A1_P4_BOARD STREQUAL "tab5")
        message(FATAL_ERROR
            "A1_P4_TOUCH=ON は -DA1_P4_BOARD=tab5 のときだけ意味がある"
            "（指定=${A1_P4_BOARD}）")
    endif()

    list(APPEND FMP3_COMPILE_DEFS P4TOUCH_TAB5=1)
    list(APPEND FMP3_INCLUDE_DIRS ${A1_P4_REPO}/esp/p4touch)

    set(A1_P4_TOUCH_SOURCES
        ${A1_P4_REPO}/esp/p4touch/p4touch_st7123.c
    )
    message(STATUS "a1-p4-touch: Tab5 タッチ（ST712x @0x55）ON")

    #
    #  ------------------------------------------------------------------------
    #  段T8（2026-08-18）: タッチのイベント駆動化（INT=GPIO23 の割込み）
    #  ------------------------------------------------------------------------
    #  判定基準は `非公開作業記録/20260818-tab5-m5-consolidation/AC.md`。
    #
    #  **既定 ON。ただし `A1_P4_TOUCH=ON` の内側なので、この option は
    #  タッチを建てない構成のコマンドラインを 1 文字も変えない**
    #  （golden の既存構成はいずれも `A1_P4_TOUCH` を渡していない）。
    #  ポーリング版（段T6/段T7 の形）は**残してある**——`-DA1_P4_TOUCH_IRQ=OFF`
    #  で戻せる（回帰の比較対象として使う。AC W1 の相 P）。
    #
    #  依存: 割込みは C-1 の CLIC 確保シム（`esp_intr_alloc`）経由なので
    #  `A1_P4_CLIC_INTR=ON` を要求する。スロットは
    #  `esp/shim/esp_shim_intr_clic_lines.h` の利用者表に
    #  **「GPIO（タッチ等） 1 本」として既に計上されている**（NSLOT は動かさない）。
    #
    option(A1_P4_TOUCH_IRQ
        "Drive the Tab5 touch panel from the GPIO23 interrupt instead of polling, stage T8"
        ON)

    if(A1_P4_TOUCH_IRQ)
        if(NOT A1_P4_CLIC_INTR)
            message(FATAL_ERROR
                "A1_P4_TOUCH_IRQ=ON は -DA1_P4_CLIC_INTR=ON を必要とする。\n"
                "  GPIO 割込み（ETS_GPIO_INTR0_SOURCE）の受け手は C-1 の\n"
                "  `esp/shim/esp_shim_intr_clic.c`（esp_intr_alloc）である。\n"
                "  ポーリングへ戻すなら -DA1_P4_TOUCH_IRQ=OFF。")
        endif()
        list(APPEND FMP3_COMPILE_DEFS P4TOUCH_IRQ=1)
        list(APPEND A1_P4_TOUCH_SOURCES
            ${A1_P4_REPO}/esp/p4touch/p4touch_irq.c
        )
        message(STATUS "a1-p4-touch: イベント駆動（GPIO23 割込み・src=74）ON")
    else()
        message(STATUS "a1-p4-touch: ポーリング（段T6/段T7 の形。IRQ は OFF）")
    endif()
endif()

#
#  probe アプリ（`A1_P4_APPDIR=touch`）は上の配線を要求する。
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "touch")
    if(NOT A1_P4_TOUCH)
        message(FATAL_ERROR
            "A1_P4_APPDIR=touch は -DA1_P4_TOUCH=ON を必要とする。")
    endif()
    if(NOT A1_P4_M5GFX)
        message(FATAL_ERROR
            "A1_P4_APPDIR=touch は -DA1_P4_M5GFX=ON を必要とする"
            "（probe は画面へ依頼文を出す）。")
    endif()
endif()

#
#  ----------------------------------------------------------------------------
#  段T7（2026-08-18）: Tab5 で M5Unified の API（M5.begin/Display/Touch）を使う
#  ----------------------------------------------------------------------------
#  判定基準は `非公開作業記録/20260818-tab5-t7-m5unified/AC.md`。
#
#  **既定は OFF**＝この option を渡さない構成は 1 バイトも変わらない
#  （golden 15 構成はいずれも渡していない）。
#
#  **上流 `M5Unified.cpp` はリンクしない。** 理由は 2 つとも実測である
#  （AC §1。`esp/p4m5u/p4m5u_m5.hpp` の冒頭にも同じ内容を書いてある）:
#
#    (1) `Power_Class::begin()` が Tab5 のとき IO エキスパンダ **0x44** へ
#        5 レジスタ書く（`reg_array_0x44`。bit4 = PWROFF_PLUSE を出力に設定）。
#        `M5Unified::_begin()` はこれを**無条件に**呼ぶ（config で切れない）。
#        本プロジェクトは 0x44 の P4/P0 に書かないことを絶対条件にしている。
#    (2) リンクの費用（増分の未定義記号。基準線＝段T5 の p4gfx_objs）:
#            utility/Touch_Class.cpp   **+0 記号**（追加 -I 1 本）
#            M5GFX.cpp（M5GFX クラス）  +11 記号
#            M5Unified 全 35 TU        **+77 記号**
#
#  ⇒ 建てるのは **`m5/M5Unified/src/utility/Touch_Class.cpp` の 1 本だけ**
#     （`M5.Touch` の状態機械そのもの。無改変・バイト同一）。
#     `M5.begin()`/`M5.update()`/`M5.Display` の facade と `lgfx::ITouch` の
#     実装は `esp/p4m5u/` にある。
#
option(A1_P4_M5UNIFIED
    "Use the M5Unified API shape (M5.begin/M5.Display/M5.Touch) on Tab5, stage T7"
    OFF)

#
#  negative control（既定 OFF）: `lgfx::ITouch` をパネルへ張らずに
#  `M5.begin()` を撃つ。**黙って成功しない**ことの実演にだけ使う。
#
option(A1_P4_M5U_NC_NOTOUCH
    "Negative control: do NOT attach the ITouch to the panel (must fail begin)"
    OFF)

if(A1_P4_M5UNIFIED)
    if(NOT A1_P4_M5GFX)
        message(FATAL_ERROR
            "A1_P4_M5UNIFIED=ON は -DA1_P4_M5GFX=ON を必要とする。\n"
            "  M5.Display の実体は段T5 の lgfx::LGFX_Device + Panel_Tab5FB である。")
    endif()
    if(NOT A1_P4_TOUCH)
        message(FATAL_ERROR
            "A1_P4_M5UNIFIED=ON は -DA1_P4_TOUCH=ON を必要とする。\n"
            "  M5.Touch の下は段T6 の esp/p4touch ドライバである。")
    endif()
    if(NOT A1_P4_BOARD STREQUAL "tab5")
        message(FATAL_ERROR
            "A1_P4_M5UNIFIED=ON は -DA1_P4_BOARD=tab5 のときだけ意味がある"
            "（指定=${A1_P4_BOARD}）")
    endif()

    set(_p4m5u_root ${A1_P4_REPO}/esp/p4m5u)
    set(_m5u_src    ${A1_P4_REPO}/m5/M5Unified/src)
    if(NOT EXISTS ${_m5u_src}/M5Unified.hpp)
        message(FATAL_ERROR
            "M5Unified の submodule が空: ${_m5u_src}\n"
            "  git submodule update --init --recursive を先に実行すること。")
    endif()

    #  C 側（probe アプリ）が `p4m5u_api.h` を引く
    list(APPEND FMP3_INCLUDE_DIRS ${_p4m5u_root})

    set(A1_P4_M5UNIFIED_ACTIVE ON)
    message(STATUS "a1-p4-m5u: M5Unified の API 面 ON "
                   "(Touch_Class のみ上流・nc_notouch=${A1_P4_M5U_NC_NOTOUCH})")
endif()

#
#  probe アプリ（`A1_P4_APPDIR=m5u`）は上の配線を要求する。
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "m5u")
    if(NOT A1_P4_M5UNIFIED)
        message(FATAL_ERROR
            "A1_P4_APPDIR=m5u は -DA1_P4_M5UNIFIED=ON を必要とする。")
    endif()
endif()

#
#  ----------------------------------------------------------------------------
#  Tab5 sample1 展示デモ（2026-11-16）
#  ----------------------------------------------------------------------------
#  設計 `非公開作業記録/20261116-tab5-sample1-demo/DESIGN.md`。
#  sample1 と logtask をシリアルポート 2（仮想コンソール，esp/console）へ向け，
#  ポート 1（USB-Serial/JTAG）のチップ SIO 関数は chip_serial.c だけに定義を
#  渡して chip_sio_* へ名前を付け替える（ソースは無改変）。esp/console/sio_mux.c が
#  sio_* を振り分ける。描画・タッチ・自動リセットは esp/demo_tab5。
#
option(A1_P4_TAB5_DEMO
    "Tab5 sample1 exhibition demo: sample1 on a virtual serial port 2 (LCD + touch keyboard)"
    OFF)
set(A1_P4_DEMO_SELFTEST_KEYS "" CACHE STRING
    "Demo self-test: keys pushed into port 2 two seconds after boot (empty = none)")
set(A1_P4_DEMO_NC_STALL_AFTER_MS "" CACHE STRING
    "Demo negative control: the display task stops feeding the watchdog after N ms (empty = never)")
set(A1_P4_DEMO_NC_INIT_FAIL "" CACHE STRING
    "Demo test: pretend the display init failed (non-empty = on)")

if(A1_P4_TAB5_DEMO)
    if(NOT A1_P4_M5UNIFIED)
        message(FATAL_ERROR "A1_P4_TAB5_DEMO=ON は -DA1_P4_M5UNIFIED=ON を必要とする。")
    endif()
    if(A1_P4_PRC_NUM GREATER 2)
        message(FATAL_ERROR
            "A1_P4_TAB5_DEMO=ON は A1_P4_PRC_NUM=1 か 2 のみ（指定=${A1_P4_PRC_NUM}）。")
    endif()
    list(APPEND FMP3_COMPILE_DEFS
        A1_TNUM_PORT_OVERRIDE=2 TASK_PORTID=2 LOGTASK_PORTID=2)
    if(NOT "${A1_P4_DEMO_SELFTEST_KEYS}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS DEMO_SELFTEST_KEYS="${A1_P4_DEMO_SELFTEST_KEYS}")
    endif()
    if(NOT "${A1_P4_DEMO_NC_STALL_AFTER_MS}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS DEMO_NC_STALL_AFTER_MS=${A1_P4_DEMO_NC_STALL_AFTER_MS})
    endif()
    if(NOT "${A1_P4_DEMO_NC_INIT_FAIL}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS DEMO_NC_INIT_FAIL=1)
    endif()
    list(APPEND FMP3_INCLUDE_DIRS
        ${A1_P4_REPO}/esp/console
        ${A1_P4_REPO}/esp/demo_tab5
        ${A1_P4_REPO}/esp/demo_tab5/logo
        ${A1_P4_REPO}/fmp3/fmp3_core/sample)
    set(A1_P4_TAB5_DEMO_SOURCES
        ${A1_P4_REPO}/esp/console/console_sio.c
        ${A1_P4_REPO}/esp/console/sio_mux.c
        ${A1_P4_REPO}/esp/console/term_model.c
        ${A1_P4_REPO}/esp/demo_tab5/kbd_layout.c
        ${A1_P4_REPO}/esp/demo_tab5/demo_restart.c
        ${A1_P4_REPO}/esp/demo_tab5/logo/logo_rgb565.c
        ${A1_P4_REPO}/fmp3/fmp3_core/sample/sample1.c)
    message(STATUS "a1-p4-demo: Tab5 sample1 デモ ON "
                   "(selftest_keys='${A1_P4_DEMO_SELFTEST_KEYS}' "
                   "nc_stall_after_ms='${A1_P4_DEMO_NC_STALL_AFTER_MS}')")
endif()
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "demo_tab5" AND NOT A1_P4_TAB5_DEMO)
    message(FATAL_ERROR "A1_P4_APPDIR=demo_tab5 は -DA1_P4_TAB5_DEMO=ON を必要とする。")
endif()

#
#  ----------------------------------------------------------------------------
#  段 7a（2026-08-16）: 外付け ESP32-C6 への SDIO トランスポート
#  ----------------------------------------------------------------------------
#  判定基準は `非公開作業記録/20260816-p4-7a-sdio/AC.md`。
#  移植元は P4 repo `wifi_p4_module/sdio_host/fmp3_sdmmc.c`（**読み取り専用**）。
#
#  **既定は OFF**＝この option を渡さない preset は 1 バイトも変わらない
#  （構成数はここに書かない＝腐るため。一覧は `python3 scripts/golden_from_presets.py --names`）。
#
#  **新しい `esp/lib/*.a` を作らない**のが本ブロックの要点である。移植元と同じく
#  IDF は**ヘッダのみ**（`hal/sdmmc_ll.h` の inline LL）を使うので、供給ビルドから
#  obj を採取する必要が無い。もし必要になったら設計が崩れた合図なので、
#  黙って足さずに記録して止まること（AC §6 (3)）。
#
option(A1_P4_SDIO
    "Bring up the SDIO transport to the external ESP32-C6 (esp-hosted slave), stage 7a"
    OFF)

#
#  SDIO ピンの明示上書き（AC-C4）。既定はボードから決まる（`esp/p4sdio/p4sdio_pins.h`）。
#  **6 個そろっていなければ configure で止める**——部分指定が黙って既定と
#  混ざる事故を作らない。
#
set(A1_P4_SDIO_PINS "" CACHE STRING
    "Override the SDIO pins as \"clk,cmd,d0,d1,d2,d3\" (all six or none)")

#
#  negative control（AC T7a-1d）用: C6 の電源を**入れずに**同じ列挙を撃つ構成。
#  「電源を入れたときだけ列挙できる」ことを示すための対照であって、
#  通常の使い方ではない。
#
option(A1_P4_SDIO_NO_POWER
    "Negative control: build the SDIO probe WITHOUT powering the C6"
    OFF)

#
#  補足実験（AC の事前登録項目ではない・後付け）: 1 回の実行の中で
#  C6 の電源を off → 列挙不能 → on → 列挙可能 まで見せる構成。
#  「拡張器のビットが C6 の電源である」ことの因果を、同一実行内で示すため。
#
option(A1_P4_SDIO_PWRCYCLE
    "Supplementary (post-hoc): power-cycle the C6 within one run to show causality"
    OFF)

#
#  ============================================================================
#  段 7b-PC-impl（2026-08-18）: 取込み物の中に閉じた振る舞いを**壊して測る**口
#  ============================================================================
#  7f README §7-2 が確かめたとおり、`cache_sync_range()` も
#  `p4sdio_wait_int()` の先読みも `p4sdio_host.c` の中に閉じている。
#  ⇒ **リンク時に別定義を差し替える形の negative control は作れない。**
#  唯一の道は「既定 OFF の恒久フックをソースへ置く」ことである
#  （`A1_P4_HOSTED_NET_NO_RX` が既に取っている形と同じ）。
#
#  **これらを ON にしたビルドは「壊した版」であって、出典の振る舞いではない。**
#  golden にも実運用にも使わない。**positive control を撃つためだけに在る。**
#
option(A1_P4_SDIO_NO_INT_FASTPATH
    "Positive control (H3-c): disable the section-31 pre-read fast path in p4sdio_wait_int()"
    OFF)

#
#  R5 応答フラグ計数（D-14）の positive control。
#  存在しない function 7 を CMD52 で読み、R5 の FUNCTION_NUMBER が
#  立つ（＝カウンタが増える）ことを実演する。**読みだけ。書かない。**
#
option(A1_P4_SDIO_R5_PC
    "Positive control (D-14): issue a deliberately bad CMD52 (function 7) at the end of the run"
    OFF)

if(A1_P4_SDIO)
    #  ---- fail-closed（前提を欠いたまま建てない）----
    if(NOT A1_P4_SEAM)
        message(FATAL_ERROR "A1_P4_SDIO=ON は -DA1_P4_SEAM=ON を必要とする（seam 専用）。")
    endif()
    if(A1_P4_METHOD_A OR A1_P4_ETH)
        message(FATAL_ERROR
            "A1_P4_SDIO=ON と 方式(a)（A1_P4_METHOD_A / A1_P4_ETH）は同時に指定できない。\n"
            "  方式(a) には IDF 本体の割込みアロケータが居るので二重管理になる。")
    endif()
    if(NOT A1_P4_CLIC_INTR)
        message(FATAL_ERROR
            "A1_P4_SDIO=ON は -DA1_P4_CLIC_INTR=ON を必要とする。\n"
            "  SDMMC の割込み（ソース 23）の受け手は C-1 のシムである。\n"
            "  線の管理は esp/shim/esp_shim_intr_clic_lines.h の利用者表が正本"
            "（SDMMC の行は既に 1 本計上されている）。")
    endif()

    #  ---- ピン上書きの検査（6 個そろっているか）----
    if(NOT A1_P4_SDIO_PINS STREQUAL "")
        string(REPLACE "," ";" _a1_sdio_pins "${A1_P4_SDIO_PINS}")
        list(LENGTH _a1_sdio_pins _a1_sdio_npin)
        if(NOT _a1_sdio_npin EQUAL 6)
            message(FATAL_ERROR
                "A1_P4_SDIO_PINS は \"clk,cmd,d0,d1,d2,d3\" の 6 個で指定すること"
                "（指定=${A1_P4_SDIO_PINS} ⇒ ${_a1_sdio_npin} 個）。\n"
                "  部分指定は既定値と混ざって静かに壊れるので受け付けない。")
        endif()
        list(GET _a1_sdio_pins 0 _a1_sdio_clk)
        list(GET _a1_sdio_pins 1 _a1_sdio_cmd)
        list(GET _a1_sdio_pins 2 _a1_sdio_d0)
        list(GET _a1_sdio_pins 3 _a1_sdio_d1)
        list(GET _a1_sdio_pins 4 _a1_sdio_d2)
        list(GET _a1_sdio_pins 5 _a1_sdio_d3)
        list(APPEND FMP3_COMPILE_DEFS
            A1_P4_SDIO_PINS_OVERRIDE=1
            A1_P4_SDIO_PIN_CLK=${_a1_sdio_clk}
            A1_P4_SDIO_PIN_CMD=${_a1_sdio_cmd}
            A1_P4_SDIO_PIN_D0=${_a1_sdio_d0}
            A1_P4_SDIO_PIN_D1=${_a1_sdio_d1}
            A1_P4_SDIO_PIN_D2=${_a1_sdio_d2}
            A1_P4_SDIO_PIN_D3=${_a1_sdio_d3})
        message(STATUS "A1_P4_SDIO: ピンを明示上書き: ${A1_P4_SDIO_PINS}")
    endif()

    #
    #  ---- 取込み監査（fail-closed。段E の型）----
    #  `esp/p4sdio/p4sdio_host.{c,h}` は P4 repo からの取込みである。
    #  「宣言済みの差分」が記録どおりであることを configure で見る。
    #  【2026-08-16・判断点 C 第 2 段】監査は 2 段構えになった:
    #    基準照合（repo 内 sha256・常に実行）＋ 出典突合（出典が在れば実行）。
    #    出典が無い機械では出典突合を skip する（**出力に明示される**）が、
    #    基準照合は実施されるので rc=0 でよい。
    #  終了コード **2 は「監査そのものが実行不能」**（repo 内基準が読めない）であって
    #  合格ではない。合格に読み替えず、警告として表示する。
    #
    execute_process(
        COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_sdio_import_audit.sh
        RESULT_VARIABLE _a1_p4_sdio_audit_rc
        OUTPUT_VARIABLE _a1_p4_sdio_audit_out
        ERROR_VARIABLE  _a1_p4_sdio_audit_err)
    if(_a1_p4_sdio_audit_rc EQUAL 0)
        message(STATUS "A1_P4_SDIO: 取込み監査 ${_a1_p4_sdio_audit_out}")
    elseif(_a1_p4_sdio_audit_rc EQUAL 2)
        message(WARNING
            "A1_P4_SDIO: 取込み監査を**実施できていない**（監査が実行不能）。\n"
            "${_a1_p4_sdio_audit_err}")
    else()
        message(FATAL_ERROR
            "A1_P4_SDIO: 取込み監査が不合格（rc=${_a1_p4_sdio_audit_rc}）。\n"
            "${_a1_p4_sdio_audit_err}")
    endif()

    list(APPEND FMP3_COMPILE_DEFS P4SDIO=1)
    list(APPEND FMP3_INCLUDE_DIRS
        ${A1_P4_REPO}/esp/p4sdio ${A1_P4_REPO}/esp/shim)

    set(A1_P4_SDIO_SOURCES
        ${A1_P4_REPO}/esp/p4sdio/p4sdio_host.c
        ${A1_P4_REPO}/esp/p4sdio/p4sdio_board.c
    )

    if(A1_P4_BOARD STREQUAL "tab5")
        #  Tab5 の C6 電源は I2C IO エキスパンダ（0x44）配下。
        #  段v-2 のビットバン I2C（`esp/p4disp/p4disp_i2c.c`）を**そのまま**使う
        #  （実装は無改変。ガード条件に P4SDIO_TAB5 を足しただけ）。
        list(APPEND FMP3_COMPILE_DEFS P4SDIO_TAB5=1)
        list(APPEND FMP3_INCLUDE_DIRS ${A1_P4_REPO}/esp/p4disp)
        list(APPEND A1_P4_SDIO_SOURCES ${A1_P4_REPO}/esp/p4disp/p4disp_i2c.c)
    endif()

    if(A1_P4_SDIO_PWRCYCLE)
        list(APPEND FMP3_COMPILE_DEFS SDIO_PROBE_PWRCYCLE=1)
        message(STATUS "A1_P4_SDIO: **補足実験**（C6 の電源を off→on して因果を見せる構成）")
    endif()

    if(A1_P4_SDIO_NO_POWER)
        list(APPEND FMP3_COMPILE_DEFS SDIO_PROBE_NO_POWER=1)
        message(STATUS "A1_P4_SDIO: **negative control**（C6 へ給電しない構成）")
    endif()

    if(A1_P4_SDIO_NO_INT_FASTPATH)
        list(APPEND FMP3_COMPILE_DEFS P4SDIO_NO_INT_FASTPATH=1)
        message(STATUS
            "A1_P4_SDIO: **positive control（H3-c）**——§31 先読み fast path を"
            "無効化した『壊した版』を建てている。実運用にも golden にも使わないこと。")
    endif()

    if(A1_P4_SDIO_R5_PC)
        list(APPEND FMP3_COMPILE_DEFS RP_SDIO_R5_PC=1)
        message(STATUS
            "A1_P4_SDIO: **positive control（D-14）**——実行の最後に "
            "func7 への CMD52（読み）を撃って R5 エラー計数が増えることを実演する。")
    endif()

    #  IDF のヘッダ（`hal/sdmmc_ll.h`・`sd_protocol_defs.h` 等）の探索路。
    #  **-idirafter**（FMP3 のヘッダを先に解決させる。段E と同じ理由）。
    execute_process(
        COMMAND bash ${A1_P4_REPO}/esp/eth/idf_incflags_esp32p4.sh
        RESULT_VARIABLE _a1_p4_sdinc_rc
        OUTPUT_VARIABLE _a1_p4_sdinc_out
        ERROR_VARIABLE  _a1_p4_sdinc_err)
    if(NOT _a1_p4_sdinc_rc EQUAL 0)
        message(FATAL_ERROR
            "IDF の -I を採取できない（rc=${_a1_p4_sdinc_rc}）。\n"
            "  先に fmp_loader を 1 回ビルドすること。\n${_a1_p4_sdinc_err}")
    endif()
    string(REPLACE "\n" ";" _a1_p4_sdinc_list "${_a1_p4_sdinc_out}")
    foreach(_d IN LISTS _a1_p4_sdinc_list)
        if(NOT "${_d}" STREQUAL "")
            list(APPEND FMP3_COMPILE_OPTIONS -idirafter${_d})
        endif()
    endforeach()
    #  `sd_protocol_defs.h` は `components/sdmmc/include`（上の -I 一覧は
    #  fmp_loader の依存から採るので sdmmc は入らない）。**ヘッダだけ**引く。
    set(_p4sdmmc_inc ${A1_P4_REPO}/esp-idf/components/sdmmc/include)
    if(NOT EXISTS ${_p4sdmmc_inc}/sd_protocol_defs.h)
        message(FATAL_ERROR
            "SD プロトコル定数のヘッダが無い: ${_p4sdmmc_inc}/sd_protocol_defs.h")
    endif()
    list(APPEND FMP3_COMPILE_OPTIONS -idirafter${_p4sdmmc_inc})

    #
    #  ROM/peripherals の番地（段E・段v-2 と同じ 3 本）。
    #  ドライバ本体は絶対番地のポインタキャストで済ませているが、再利用する
    #  `p4disp_i2c.c` が `hal/gpio_ll.h` 経由で **`GPIO` / `IO_MUX` の実体**と
    #  ROM の `esp_rom_delay_us` を参照する（実測: 付けないとリンクが落ちる）。
    #
    set(_p4sd_ld_soc ${A1_P4_REPO}/esp-idf/components/soc/esp32p4/ld)
    set(_p4sd_ld_rom ${A1_P4_REPO}/esp-idf/components/esp_rom/esp32p4/ld)
    foreach(_s ${_p4sd_ld_soc}/esp32p4.peripherals.ld
               ${_p4sd_ld_rom}/esp32p4.rom.ld
               ${_p4sd_ld_rom}/esp32p4.rom.api.ld)
        if(NOT EXISTS ${_s})
            message(FATAL_ERROR "リンカスクリプトが無い: ${_s}")
        endif()
        list(APPEND FMP3_LINK_OPTIONS -Wl,-T,${_s})
    endforeach()

    #
    #  C-1 のスロット cfg と SDIO のカーネルオブジェクトを**アプリの cfg より前に**
    #  足す（段v-2 と同じ理由。忘れると `esp_intr_alloc()` は成功するのに
    #  `ena_int()` が E_OBJ(-41) で落ち、**割込みが 1 本も来ない**）。
    #
    list(APPEND FMP3_CFG_FILES
        ${A1_P4_REPO}/esp/shim/esp_shim_intr_clic.cfg
        ${A1_P4_REPO}/esp/p4sdio/p4sdio.cfg)
endif()

#
#  probe アプリ（`A1_P4_APPDIR=sdio`）は上の配線を要求する。
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "sdio" AND NOT A1_P4_SDIO)
    message(FATAL_ERROR
        "A1_P4_APPDIR=sdio は -DA1_P4_SDIO=ON を必要とする。")
endif()

# ============================================================================
#  段7b: esp-hosted ホスト層の FMP3 写像（`hosted_osi_funcs_t` の vtable）
#
#  **既定 OFF。**`A1_P4_HOSTED` を指定しない golden 構成は不変である
#  （2026-08-18 段P4G で `seam-p4-hosted-wifi` を新設したので、**指定する構成が 1 本ある**）。
#  判定基準は `非公開作業記録/20260816-p4-7b-hosted/AC.md`、
#  取込みの出典と改変は `esp/p4hosted/IMPORT_PROVENANCE.md` が正本。
#
#  この段は SDIO の**上**に載るので、7a の配線（A1_P4_SDIO）を丸ごと要求する。
# ============================================================================
option(A1_P4_HOSTED
    "Map the esp-hosted OS-abstraction vtable (hosted_osi_funcs_t) onto FMP3, stage 7b"
    OFF)

#
#  H4-f の negative control（AC §4）: ホストが `ESP_OPEN_DATA_PATH` を
#  **書かない**版。これで INIT event が来なければ、「勝手に来ていたのではない」
#  ＝ホストの書込みが本当にトリガである、と言える。
#
option(A1_P4_HOSTED_NO_TRIGGER
    "Negative control: do NOT write ESP_OPEN_DATA_PATH to the slave"
    OFF)

#
#  静的タスクプールの 1 本あたりスタック[byte]。**既定は空＝出典の値（8192）**。
#
#  なぜ要るか: 出典のプールは 8 本 x 8192 = 64KB を .bss に取る。7b の probe は
#  `_h_thread_create` を 1 度も呼ばない（上流ドライバをリンクしないので呼ぶ主体が
#  居ない）ので、**PSRAM 変種のような側実験で RAM が足りないときだけ**縮める。
#
#  **本体構成では指定しないこと。** 指定すると、将来 hosted のスレッドを実際に
#  起こしたときにスタック不足で「不定なタイミング・箇所でのクラッシュ」になる
#  ——出典が 2026-07-09 に 4096 で踏んだのがまさにそれ（JTAG で特定するまで
#  原因が分からなかった）。ここを触る構成は、記録に「触った」と書くこと。
#
set(A1_P4_HOSTED_POOL_TASK_STACK "" CACHE STRING
    "Override HOSTED_POOL_TASK_STACK_SIZE (side experiments only; empty = upstream 8192)")

if(A1_P4_HOSTED)
    if(NOT A1_P4_SDIO)
        message(FATAL_ERROR
            "A1_P4_HOSTED=ON は -DA1_P4_SDIO=ON を必要とする。\n"
            "  vtable の SDIO スロットは `p4sdio_*` を呼ぶ（7a の配線が要る）。")
    endif()

    #
    #  ---- H1: vtable の二重宣言に対する静的検査（**取込みより先に入れた**）----
    #
    #  上流ヘッダ A（`upstream/esp_hosted_os_abstraction.h`）から機械生成した
    #  `offsetof` と**型**の `_Static_assert` を、適合層ヘッダ B を見る TU
    #  （`p4hosted_osi.c`）でコンパイルする。ずれたらビルドが落ちる。
    #
    #  ここ（configure 時）で走らせるのは「名前・順序の食い違い」と
    #  「生成物の陳腐化」を**早く**落とすため。**検査の本体はコンパイルである。**
    #  マクロは B が自分で定義している値と同じものを A へ渡す
    #  （違う値で抽出したら検査にならない。食い違えば名前一覧が合わず落ちる）。
    #
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env python3
                ${A1_P4_REPO}/cmake/a1_p4_hosted_vtable_check.py
                --cc cc
                --header-a ${A1_P4_REPO}/esp/p4hosted/upstream/esp_hosted_os_abstraction.h
                --header-b ${A1_P4_REPO}/esp/p4hosted/p4hosted_osi.h
                -D "H_TRANSPORT_SPI 1" -D "H_TRANSPORT_SDIO 2"
                -D "H_TRANSPORT_SPI_HD 3" -D "H_TRANSPORT_UART 4"
                -D "H_TRANSPORT_IN_USE 2" -D "H_USE_MEMPOOL 0"
                -I ${A1_P4_REPO}/cmake/hosted_vtable_stub
                --inc-b ${A1_P4_REPO}/cmake/hosted_vtable_stub
                --contract ${A1_P4_REPO}/esp/p4hosted/generated/hosted_vtable_contract.h
        RESULT_VARIABLE _a1_p4_vt_rc
        OUTPUT_VARIABLE _a1_p4_vt_out
        ERROR_VARIABLE  _a1_p4_vt_err)
    if(_a1_p4_vt_rc EQUAL 0)
        string(STRIP "${_a1_p4_vt_out}" _a1_p4_vt_msg)
        message(STATUS "A1_P4_HOSTED: vtable 静的検査 ${_a1_p4_vt_msg}")
    elseif(_a1_p4_vt_rc EQUAL 2)
        #  「検査できなかった」を「合格」に読み替えない。
        message(WARNING
            "A1_P4_HOSTED: vtable 静的検査を**実施していない**（検査不能）\n"
            "${_a1_p4_vt_err}\n"
            "  ※ コンパイル時の `_Static_assert` は生成物が在る限り効く。")
    else()
        message(FATAL_ERROR
            "A1_P4_HOSTED: vtable 静的検査が**不合格**\n${_a1_p4_vt_err}${_a1_p4_vt_out}")
    endif()

    #  ---- 取込み監査（fail-closed・3 値）----
    execute_process(
        COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_hosted_import_audit.sh
        RESULT_VARIABLE _a1_p4_hi_rc
        OUTPUT_VARIABLE _a1_p4_hi_out
        ERROR_VARIABLE  _a1_p4_hi_err)
    if(_a1_p4_hi_rc EQUAL 0)
        string(STRIP "${_a1_p4_hi_out}" _a1_p4_hi_msg)
        message(STATUS "A1_P4_HOSTED: ${_a1_p4_hi_msg}")
    elseif(_a1_p4_hi_rc EQUAL 2)
        message(WARNING
            "A1_P4_HOSTED: 取込み監査を**実施できていない**（監査が実行不能）\n${_a1_p4_hi_out}")
    else()
        message(FATAL_ERROR
            "A1_P4_HOSTED: 取込み監査が**不合格**\n${_a1_p4_hi_err}${_a1_p4_hi_out}")
    endif()

    list(APPEND FMP3_COMPILE_DEFS P4HOSTED=1)
    list(APPEND FMP3_INCLUDE_DIRS
        ${A1_P4_REPO}/esp/p4hosted
        ${A1_P4_REPO}/esp/p4hosted/upstream)

    if(A1_P4_HOSTED_NO_TRIGGER)
        list(APPEND FMP3_COMPILE_DEFS HPROBE_NO_TRIGGER=1)
        message(STATUS "A1_P4_HOSTED: **negative control**（トリガを書かない構成）")
    endif()

    if(NOT A1_P4_HOSTED_POOL_TASK_STACK STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS
            HOSTED_POOL_TASK_STACK_SIZE=${A1_P4_HOSTED_POOL_TASK_STACK})
        message(WARNING
            "A1_P4_HOSTED: 静的タスクプールのスタックを "
            "${A1_P4_HOSTED_POOL_TASK_STACK} バイトへ**縮めている**（出典は 8192）。\n"
            "  side experiment 専用。hosted のスレッドを起こす構成で使ってはならない。")
    endif()

    set(A1_P4_HOSTED_SOURCES
        ${A1_P4_REPO}/esp/p4hosted/p4hosted_osi.c
        ${A1_P4_REPO}/esp/p4hosted/p4hosted_pools.c
    )

    #  写像層のカーネルオブジェクト（静的プール）。**P4 専用で閉じる**
    #  ——このファイルは `A1_P4_HOSTED` のときにしか FMP3_CFG_FILES へ入らず、
    #  Xtensa 共通の cfg には 1 行も触れていない。
    list(APPEND FMP3_CFG_FILES ${A1_P4_REPO}/esp/p4hosted/p4hosted.cfg)
endif()

#
#  ----------------------------------------------------------------------------
#  段 7c（2026-08-16）: RPC / protobuf の互換を測る配線（**既定 OFF**）
#  ----------------------------------------------------------------------------
#  上流の RPC 実装（`esp_hosted_rpc.pb-c.c` = 32955 行）も `protobuf-c.c`
#  （3672 行）も**リンクしない**。要求 1 本ぶんの符号化・復号を自前で書く。
#  ⇒ 必要なのは **RPC ID と field 番号だけ**であり、それは
#     `cmake/a1_p4_rpc_proto_extract.py` が**出典の生成コードから機械抽出**する。
#     手で書き写さない（AC §3-2。7a §6-3 で踏んだ「名前から期待値を作る」型）。
#
option(A1_P4_RPC
    "Hand-roll the esp-hosted RPC (protobuf) wire format to measure 1.4.x/2.12.x compatibility, stage 7c"
    OFF)

#
#  R2-g の negative control（AC §3-4）: RPC 要求を**送らない**版。
#  これで応答が来なければ、「勝手に来ていたのではない」と言える。
#
option(A1_P4_RPC_NO_REQUEST
    "Negative control: do NOT send the RPC request"
    OFF)

#
#  R4a-3 の negative control（AC §5-2）: **わざと外したパスワード**で 1 回撃つ。
#  「常に connected=1 を返す判定ではない」ことの実演。値は印字しない。
#
option(A1_P4_RPC_BAD_PASS
    "Negative control: connect with a deliberately wrong password"
    OFF)

if(A1_P4_RPC)
    if(NOT A1_P4_HOSTED)
        message(FATAL_ERROR
            "A1_P4_RPC=ON は -DA1_P4_HOSTED=ON を必要とする。\n"
            "  RPC は vtable 経由の SDIO 転送（7b の配線）の上に載る。")
    endif()

    #
    #  ---- R2-i: 生成物が陳腐化していないことを configure で照合する ----
    #
    #  生成物（`esp/p4hosted/generated/hosted_rpc_ids.h`）は**コミットしてある**。
    #  ここで抽出元から生成し直して突き合わせる。差があれば FATAL。
    #  「生成されなかったから通った」を作らない（7b の vtable 契約と同じ規約）。
    #
    #  実ズレを検知することの実演は `cmake/a1_p4_rpc_proto_selftest.sh`
    #  （positive control 9 件）。
    #
    #  【2026-08-16・判断点 C 第 2 段】抽出元を**出典 repo から直接読む**のをやめた。
    #  抽出元 2 本は `esp/p4hosted/upstream/proto/` へバイト同一で取り込んであり、
    #  照合は `cmake/a1_p4_rpc_ids_audit.sh` が
    #    (1) 抽出元が repo 内基準どおりか → (2) 抽出し直して生成物と一致するか
    #    → (3) 出典が在れば抽出元が出典とバイト同一か（無ければ skip と明示）
    #  の順で行う。出典が無い機械でも (1)(2) は実施できるので、
    #  **旧版のような「検査不能」警告は出なくなった**。
    #
    execute_process(
        COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_rpc_ids_audit.sh
        RESULT_VARIABLE _a1_p4_rpc_rc
        OUTPUT_VARIABLE _a1_p4_rpc_out
        ERROR_VARIABLE  _a1_p4_rpc_err)
    if(_a1_p4_rpc_rc EQUAL 0)
        string(STRIP "${_a1_p4_rpc_out}" _a1_p4_rpc_msg)
        message(STATUS "A1_P4_RPC: ${_a1_p4_rpc_msg}")
    elseif(_a1_p4_rpc_rc EQUAL 2)
        #  「検査できなかった」を「合格」に読み替えない。
        #  ここに来るのは repo 内基準そのものが読めない＝**監査が壊れている**とき。
        message(WARNING
            "A1_P4_RPC: RPC ID の抽出照合を**実施できていない**（監査が実行不能）\n"
            "${_a1_p4_rpc_err}\n"
            "  ※ 生成物に埋め込んだ `_Static_assert`（payload field == msg_id）は"
            " 生成物が在る限りコンパイル時に効く。")
    else()
        message(FATAL_ERROR
            "A1_P4_RPC: RPC ID の抽出照合が**不合格**\n"
            "${_a1_p4_rpc_err}${_a1_p4_rpc_out}")
    endif()

    list(APPEND FMP3_COMPILE_DEFS P4HOSTED_RPC=1)

    #
    #  ---- 資格情報（SSID/PASS）----
    #
    #  **既定は `esp/boot/wifi_credentials.golden.sh`（コミット済みダミー）**。
    #  実 AP へ繋ぐときだけ `-DA1_LIVE_CREDS=ON` を明示する（golden ではなくなる）。
    #  実装は `cmake/a1_creds.cmake` と**同じ 1 本**を使う——秘密を扱うコードを
    #  2 箇所に複製すると、必ず片方が古くなる（マクロが作られた理由そのもの）。
    #
    set(R ${A1_P4_REPO})
    set(WIFI_COPT "")
    include(${A1_P4_REPO}/cmake/a1_creds.cmake)
    a1_creds_header_into_copt()
    list(APPEND FMP3_COMPILE_OPTIONS ${WIFI_COPT})
    message(STATUS "A1_P4_RPC: creds = ${_a1_creds_origin}")

    if(A1_P4_RPC_NO_REQUEST)
        list(APPEND FMP3_COMPILE_DEFS RPCPROBE_NO_REQUEST=1)
        message(STATUS "A1_P4_RPC: **negative control**（RPC 要求を送らない構成）")
    endif()

    if(A1_P4_RPC_BAD_PASS)
        list(APPEND FMP3_COMPILE_DEFS RPCPROBE_BAD_PASS=1)
        message(STATUS "A1_P4_RPC: **negative control**（誤ったパスワードで接続を試す構成）")
    endif()

    #
    #  ---- 穴 14（接続の安定性）の実験口。**どちらも既定では渡さない** ----
    #  `非公開作業記録/20260818-p4-hole14-assoc-stability/`
    #
    #   A1_P4_H14_LOOP=<n>  同じ起動の中で「きれいに切る -> 走査 -> 接続」を
    #                       n 回繰り返し、1 周 1 行で数える（母数を稼ぐため）。
    #                       **この構成は以降の段（DHCP/ping/TCP…）を撃たない。**
    #   A1_P4_H14_NOFIX=ON  切断イベントの基準点を「直す前」へ戻す
    #                       （**negative control**。撃ち直しが発火しない）。
    #
    if(DEFINED A1_P4_H14_LOOP AND NOT "${A1_P4_H14_LOOP}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RPCPROBE_H14_LOOP=${A1_P4_H14_LOOP}U)
        message(STATUS
            "A1_P4_RPC: **穴 14 の実験**（接続を ${A1_P4_H14_LOOP} 周繰り返す構成）")
    endif()
    if(A1_P4_H14_NOFIX)
        list(APPEND FMP3_COMPILE_DEFS RPCPROBE_H14_NOFIX=1)
        message(STATUS
            "A1_P4_RPC: **negative control**（穴 14 の修正を戻した構成）")
    endif()

    #
    #  ---- 穴 15（受信を消費しないと RPC 経路ごと詰まる）の実験口 ----
    #  **どちらも既定では渡さない。** `非公開作業記録/20260818-p4-hole15-rpc-clog/`
    #
    #   A1_P4_H15_GAP=<秒>  接続が成立したあと、**受信を一切消費しない**時間を
    #                       <秒> 秒つくり、その間 1 秒ごとにスレーブ側の滞留長
    #                       （`ESP_SLAVE_PACKET_LEN_REG` の読みは非破壊）と
    #                       逆向きのクレジットを印字する。最後に 1 回だけ吸って
    #                       RPC が通るかを見る（H15-1 / H15-2）。
    #                       **これが穴 15 の決定的な再現手順である。**
    #   A1_P4_H15_NOFIX=ON  `len > sizeof(rp_rx)` のとき「読まずに戻る」という
    #                       直す前の枝へ戻す（**negative control**。
    #                       これを入れると恒久的に詰まる）。
    #
    if(DEFINED A1_P4_H15_GAP AND NOT "${A1_P4_H15_GAP}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RPCPROBE_H15_GAP=${A1_P4_H15_GAP}U)
        message(STATUS
            "A1_P4_RPC: **穴 15 の実験**（接続後 ${A1_P4_H15_GAP} 秒間、受信を消費しない）")
    endif()
    if(A1_P4_H15_NOFIX)
        list(APPEND FMP3_COMPILE_DEFS RPCPROBE_H15_NOFIX=1)
        message(STATUS
            "A1_P4_RPC: **negative control**（穴 15 の修正を戻した構成＝恒久的に詰まる）")
    endif()
endif()

#
#  ----------------------------------------------------------------------------
#  段 7d（2026-08-16）: esp-hosted の 802.3 データパス ＋ lwIP netif（**既定 OFF**）
#  ----------------------------------------------------------------------------
#  判定基準は `非公開作業記録/20260816-p4-7d-datapath/AC.md`。
#
#  【`A1_P4_SEAM_ETH` との違い（同型だが軽い）】
#    段E-seam: EMAC + IP101GRI + esp_eth(libeth.a) + lwIP。esp_eth が FreeRTOS API を
#              直接呼ぶので `--wrap` 13 記号と `eth_os_fmp3.c` が要った。
#    段7d    : パケット源は esp-hosted（SDIO）。**esp_eth も libeth.a も使わない**ので
#              `--wrap` は 1 記号も要らない。要るのは lwIP 本体と、その OS 抽象
#              （`esp/eth/lwip_port/`）だけである。
#
#  【`esp/eth/lwip_port` を `esp/lwip_port` へ引き上げなかった理由（判断の記録）】
#  引き上げるのが構造としては正しい。しかし
#    (1) `esp/eth/lwip_port/{lwipopts.h,sys_arch.c,fmp3_lwip_pools.c}` は
#        出典 P4 repo の `wifi_p4_module/lwip_port/` と**バイト同一**である
#        （＝もともと esp-hosted 用に書かれたものが段E で eth に流用された。
#          EMAC 結合はゼロ）。**そのままの場所で共有できる。**
#    (2) 移すと `esp/eth/IMPORT_PROVENANCE.md` と
#        `cmake/a1_p4_eth_import_audit.sh` の記録を録り直すことになり、
#        段E-seam の実績ある監査を 7d の都合で崩す。
#  ⇒ **移さずに、そのままの場所を両者が参照する。** 引き上げは、
#     どちらの段も落ち着いてから独立の一手でやるべき仕事である。
#
#  既定は OFF＝この option を渡さない preset は 1 バイトも変わらない
#  （2026-08-18 段P4G で `seam-p4-hosted-wifi` を新設したので、**渡す preset が 1 本ある**。
#   構成数はここに書かない＝腐るため。一覧は `python3 scripts/golden_from_presets.py --names`）。
#
option(A1_P4_HOSTED_NET
    "Wire the esp-hosted 802.3 datapath and lwIP netif into the seam build (stage 7d)"
    OFF)

#
#  R2-e の **negative control**（AC §2）: 受信したフレームを netif へ**渡さない**版。
#  これで DHCP が成立しなければ、「動いた」のは配線の結果だと言える。
#
option(A1_P4_HOSTED_NET_NO_RX
    "Negative control: do NOT feed received STA frames into lwIP (stage 7d R2-e)"
    OFF)

#
#  【段 7g・W2】lwIP の DNS リゾルバ。**既定 OFF**。
#
#  なぜ既定 OFF なのか（`A1_P4_HOSTED_CLEAN_STOP` を既定 ON にした 7f とは事情が違う）:
#    - DNS を入れるには lwIP の設定を変える必要があり、その設定は**取込み物**
#      （`esp/eth/lwip_port/include/lwipopts.h`。`esp/eth/IMPORT_PROVENANCE.md` に
#       sha256 登録済み）に書かれている。取込み物は触らない方針なので、
#      **重ね書きヘッダ**（`esp/p4hosted/net/lwipopts_dns/lwipopts.h`）を探索路の
#      手前に置く形にした。
#    - 重ね書きは `liblwip.a` にも効かせないと**無言で食い違う**（プール表と
#      `dns.c` の実体は .a 側に焼かれる）。⇒ **専用の .a を別に建てる必要がある**。
#    - つまり ON にすると**前提の手順が 1 つ増える**。既定 ON にすると、
#      その手順を知らないビルドが FATAL_ERROR で止まる（あるいは最悪、
#      DNS の無い .a を掴む）。⇒ **opt-in にする。**
#
#  ON にする前に、対の .a を建てること:
#    PORT_EXTRA=$PWD/esp/p4hosted/net/lwipopts_dns \
#    OUT_DIR=$PWD/esp/lib/lwip_esp32p4_espidf_dns \
#      bash esp/boot/build_lwip_lib_espidf_esp32p4.sh
#
option(A1_P4_HOSTED_DNS
    "Enable the lwIP DNS resolver for the hosted datapath (stage 7g; needs the DNS liblwip.a)"
    OFF)

#  **黙って無効にしない**（指定したのに何も起きない、が一番たちが悪い）
if(A1_P4_HOSTED_DNS AND NOT A1_P4_HOSTED_NET)
    message(FATAL_ERROR
        "A1_P4_HOSTED_DNS=ON は -DA1_P4_HOSTED_NET=ON を必要とする（lwIP の上に載る）。")
endif()

#
#  【段 P4-TCPSND（`非公開作業記録/20260818-p4-tcp-sndbuf/`）】TCP **送信窓**の実験。
#  **既定は空文字列＝何も起きない**（既定ビルドと golden は 1 ビットも動かない）。
#
#  7g §7 が「スループットの天井の第一候補」と名指しした lwIP の送信窓
#  `TCP_SND_BUF`（土台 = 4 * TCP_MSS = 5 840 B）を差し替えて真偽を測る。
#  値と設計の正本は各重ね書きヘッダの冒頭:
#
#    big  … 65 534（上流 esp-hosted と同値）＋ 付随して QUEUELEN/SEG/MEM_SIZE
#    half … 2 * TCP_MSS = 2 920（**positive control**。窓だけを 1 個減らす）
#    mem  … big からメモリ 3 個だけ（**negative control**。窓は土台のまま）
#
#  ⇒ **big と mem の差は `TCP_SND_BUF` ただ 1 個**である（1 因子実験）。
#
#  DNS の重ね書きを土台にしているので `-DA1_P4_HOSTED_DNS=ON` を要求する
#  （判定 63 件をそのまま採って非退行を比べるため）。
#
set(A1_P4_HOSTED_TCP_SND "" CACHE STRING
    "TCP send-window experiment overlay (stage P4-TCPSND): empty(default) | big | half | mem")
set_property(CACHE A1_P4_HOSTED_TCP_SND PROPERTY STRINGS "" big half mem)

if(NOT "${A1_P4_HOSTED_TCP_SND}" STREQUAL "")
    #  **綴り間違いを黙って既定に落とさない**（それが一番たちが悪い）
    if(NOT "${A1_P4_HOSTED_TCP_SND}" MATCHES "^(big|half|mem)$")
        message(FATAL_ERROR
            "A1_P4_HOSTED_TCP_SND の値が不正: '${A1_P4_HOSTED_TCP_SND}'\n"
            "  使えるのは big / half / mem のいずれか（空 = 既定の窓）。")
    endif()
    if(NOT A1_P4_HOSTED_NET)
        message(FATAL_ERROR
            "A1_P4_HOSTED_TCP_SND は -DA1_P4_HOSTED_NET=ON を必要とする。")
    endif()
    if(NOT A1_P4_HOSTED_DNS)
        message(FATAL_ERROR
            "A1_P4_HOSTED_TCP_SND は -DA1_P4_HOSTED_DNS=ON を必要とする\n"
            "  （重ね書きが DNS 版を土台にしているため。段 AC の E4 で判定 63 件を\n"
            "    そのまま比べる設計になっている）。")
    endif()
endif()

#
#  【段 P4-TCPSND】コンソール出力の待ち上限（`TARGET_FPUT_TXWAIT_SPIN`）。
#  **既定では渡さない**（`target_kernel_impl.c` の既定 20000 が正本）。
#  **target 層のファイルは書き換えない**（`#ifndef` があるので -D で足りる）。
#
#  何のためにあるのか（**速くするためではない。切り分けのため**）:
#  本 repo の同期出力は `p4hosted_prt_beg()` が `loc_cpu()` を取ってから
#  1 行ぶんの文字を USB-Serial-JTAG の FIFO へ押し込む。FIFO（64 B）が
#  埋まると `TARGET_FPUT_TXWAIT_SPIN` 回まで**割込みを止めたまま待つ**
#  （段 P4TS `非公開作業記録/20260817-p4-target-uart-spin/`）。
#  `rpc_probe.c` は**受信パケット 1 個につき 1 行**出すので、
#  この待ちがデータパスの律速になっている疑いがある。
#  0 を渡すと「待たずに捨てる」側へ倒れる（`target_fput_n_dropped` が増える）
#  ので、**同じアプリ・同じ台本で「出力の待ちだけ」を外した A/B が撃てる**。
#  ⇒ 出力が律速なら PC 側実測が跳ね、そうでなければ動かない。
#
if(DEFINED A1_P4_FPUT_TXWAIT_SPIN AND NOT "${A1_P4_FPUT_TXWAIT_SPIN}" STREQUAL "")
    list(APPEND FMP3_COMPILE_DEFS
         TARGET_FPUT_TXWAIT_SPIN=${A1_P4_FPUT_TXWAIT_SPIN}U)
    message(STATUS
        "A1_P4: **コンソール出力の待ち上限を上書きしている** "
        "TARGET_FPUT_TXWAIT_SPIN=${A1_P4_FPUT_TXWAIT_SPIN}"
        "（既定 20000。小さくすると出力が欠ける——切り分け専用）")
endif()

if(A1_P4_HOSTED_NET)
    #  ---- fail-closed（黙って片方を勝たせない）----
    if(NOT A1_P4_HOSTED)
        message(FATAL_ERROR
            "A1_P4_HOSTED_NET=ON は -DA1_P4_HOSTED=ON を必要とする（vtable の上に載る）。")
    endif()
    if(NOT A1_P4_RPC)
        message(FATAL_ERROR
            "A1_P4_HOSTED_NET=ON は -DA1_P4_RPC=ON を必要とする。\n"
            "  STA 接続（Wi-Fi 制御面）と MAC 取得は RPC 経由である。")
    endif()
    if(A1_P4_SEAM_ETH OR A1_P4_ETH OR A1_P4_METHOD_A)
        message(FATAL_ERROR
            "A1_P4_HOSTED_NET=ON は Ethernet の配線（A1_P4_SEAM_ETH / A1_P4_ETH /\n"
            "  A1_P4_METHOD_A）と同時に指定できない。lwIP の netif と cfg が二重になる。")
    endif()

    set(_hnet_lwip ${A1_P4_REPO}/esp/eth/lwip_port)

    #
    #  探索路。**`lwip_port` が lwIP 本体より先**（`lwipopts.h` と `arch/cc.h` を
    #  こちらのものにするため。順序を間違えると IDF 既定の設定で組まれる）。
    #
    #
    #  【段 7g】DNS を入れるときだけ、**重ね書きの `lwipopts.h` を `${_hnet_lwip}/include`
    #  より先**に置く（取込み物は 1 バイトも触らない。理由の正本は
    #  `esp/p4hosted/net/lwipopts_dns/lwipopts.h` の冒頭）。
    #  **順序が命**である——後ろに置くと土台の `LWIP_DNS 0` が勝ち、
    #  「ヘッダ上は DNS が無いのに .a には在る」形になる。
    #
    set(_hnet_lwip_over "")
    if(A1_P4_HOSTED_DNS)
        set(_hnet_lwip_over ${A1_P4_REPO}/esp/p4hosted/net/lwipopts_dns)
    endif()
    #
    #  【段 P4-TCPSND】送信窓の実験。**DNS の重ね書きを更に重ね書きする**
    #  （実験用ヘッダが `../lwipopts_dns/lwipopts.h` を相対で取り込む形なので、
    #    探索路に置くのは実験用の 1 枚だけでよい）。
    #
    if(NOT "${A1_P4_HOSTED_TCP_SND}" STREQUAL "")
        set(_hnet_lwip_over
            ${A1_P4_REPO}/esp/p4hosted/net/lwipopts_snd_${A1_P4_HOSTED_TCP_SND})
    endif()

    list(APPEND FMP3_INCLUDE_DIRS
        ${A1_P4_REPO}/esp/p4hosted/net
        ${_hnet_lwip_over}
        ${_hnet_lwip}
        ${_hnet_lwip}/include
        ${A1_P4_REPO}/esp-idf/components/lwip/lwip/src/include
        ${A1_P4_REPO}/esp/p4shim
    )

    #
    #  **設定が違う .a は道も分ける**（同じ道に置くと段E の Ethernet が
    #  知らないうちに別設定の lwIP を掴む）。
    #
    if(NOT "${A1_P4_HOSTED_TCP_SND}" STREQUAL "")
        #  【段 P4-TCPSND】設定が違う .a は**道も分ける**（DNS 版とも分ける）
        set(_hnet_lwip_lib
            ${A1_P4_REPO}/esp/lib/lwip_esp32p4_espidf_snd_${A1_P4_HOSTED_TCP_SND}/liblwip.a)
        set(_hnet_lwip_how
            "PORT_EXTRA=$ENV{PWD}/esp/p4hosted/net/lwipopts_snd_${A1_P4_HOSTED_TCP_SND} "
            "OUT_DIR=$ENV{PWD}/esp/lib/lwip_esp32p4_espidf_snd_${A1_P4_HOSTED_TCP_SND} "
            "bash esp/boot/build_lwip_lib_espidf_esp32p4.sh")
    elseif(A1_P4_HOSTED_DNS)
        set(_hnet_lwip_lib ${A1_P4_REPO}/esp/lib/lwip_esp32p4_espidf_dns/liblwip.a)
        set(_hnet_lwip_how
            "PORT_EXTRA=$ENV{PWD}/esp/p4hosted/net/lwipopts_dns "
            "OUT_DIR=$ENV{PWD}/esp/lib/lwip_esp32p4_espidf_dns "
            "bash esp/boot/build_lwip_lib_espidf_esp32p4.sh")
    else()
        set(_hnet_lwip_lib ${A1_P4_REPO}/esp/lib/lwip_esp32p4_espidf/liblwip.a)
        set(_hnet_lwip_how "bash esp/boot/build_lwip_lib_espidf_esp32p4.sh")
    endif()
    if(NOT EXISTS ${_hnet_lwip_lib})
        message(FATAL_ERROR
            "依存ライブラリが無い: ${_hnet_lwip_lib}\n"
            "  先に作ること: ${_hnet_lwip_how}")
    endif()
    list(APPEND FMP3_LINK_LIBS ${_hnet_lwip_lib})

    #
    #  リンカ断片を**実体版へ切り替える**（探索路そのものを差し替える）。
    #  `.bss_high` が要る理由と、段E-seam の `esp/p4shim/` を使い回さない理由は
    #  `esp/p4hosted/net/ldfrag/p4_bss_high.ld` の冒頭が正本
    #  （要約: 段 7c の時点で sram_low の空きは **144 バイト**しかなく、
    #   lwIP を載せると 38,784 B 超過する。`liblwip.a` の .bss に加えて
    #   `target_heap`(64KB) も RAM_HIGH へ逃がす。**容量は減らさない**）。
    #
    set(A1_P4_LDFRAG_DIR ${A1_P4_REPO}/esp/p4hosted/net/ldfrag)

    #
    #  ROM のリンカスクリプト（`esp32p4.rom.ld` / `.rom.api.ld`）は**足さない**
    #  ——7a の `A1_P4_SDIO` ブロック（同ファイル上部）が既に足しており、
    #  ここでも足すと同じ `-T` が 2 回並ぶ。**重複は「効いているように見えて
    #  実は 1 つ目しか効いていない」形の温床**なので、供給元を 1 箇所に保つ
    #  （実際に configure 出力で 2 回並んでいるのを見つけて外した）。
    #

    #
    #  lwIP の sys_arch はカーネルオブジェクト（sem/mtx/mbox/thread）を静的
    #  プールから払い出す。その cfg を**アプリの cfg より前に**足す。
    #
    list(APPEND FMP3_CFG_FILES ${_hnet_lwip}/fmp3_lwip_pools.cfg)

    #
    #  ヒープは**触らない**。target 層の既定が既に 64KB（実測 `.bss.target_heap`
    #  = 0x10000）であり、ここで `TARGET_HEAP_SIZE` を渡しても同じ値になる
    #  ——**同じ値を 2 箇所で決めない**（7a の AC-C3）。足りなくなったら
    #  `-DA1_P4_HEAP_SIZE` ではなく target 層の既定を測ってから動かすこと。
    #  置き場所だけ RAM_HIGH へ移す（上のリンカ断片）。
    #

    list(APPEND FMP3_COMPILE_DEFS P4HOSTED_NET=1)

    #  疎通先（**IP は秘密ではない**ので値を渡してよい）
    if(DEFINED A1_P4_NET_SERVER_IP AND NOT "${A1_P4_NET_SERVER_IP}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RP_NET_SERVER_IP="${A1_P4_NET_SERVER_IP}")
    endif()
    if(DEFINED A1_P4_NET_NC_IP AND NOT "${A1_P4_NET_NC_IP}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RP_NET_NC_IP="${A1_P4_NET_NC_IP}")
    endif()

    #
    #  H3-c（R12）の回数と閾値。**既定は渡さない**（`rpc_probe.c` の既定が正本
    #  ——同じ値を 2 箇所で決めない）。閾値を実測で置き直したときに
    #  「建て直さずに動かして確かめる」ための口である（段 7g-H3c-live）。
    #
    if(DEFINED A1_P4_H3C_ITER AND NOT "${A1_P4_H3C_ITER}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RP_H3C_ITER=${A1_P4_H3C_ITER}U)
    endif()
    if(DEFINED A1_P4_H3C_MAX_US AND NOT "${A1_P4_H3C_MAX_US}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RP_H3C_MAX_US=${A1_P4_H3C_MAX_US}U)
    endif()

    #
    #  【段 P4-TCPSND】R5-b の一方向送信の総量（`rpc_probe.c` の既定は 100 KiB）。
    #  **既定では渡さない**（`rpc_probe.c` の既定が正本。golden は不変）。
    #
    #  なぜ外へ出すのか（**測定を黙って壊す仕組みへの対処**）:
    #  `p4hosted_netops_tcp_send()` が測る `elapsed_ms` は「最後の `lwip_send()` が
    #  返るまで」であって「相手が受け取り終わるまで」ではない。⇒ **送信窓 `W` の分は
    #  まだ空を飛んでいるのに「送った」と数える**ので、見かけの速度が実速度の
    #  `T / (T - W)` 倍に膨らむ。`W` を 5 840 -> 65 534 に上げる実験では、
    #  `T = 100 KiB` のままだと**実速度が 1 ビットも変わらなくても「2.78 倍速く
    #  なった」という数字が出る**（仮説を支持する見た目をしたアーティファクト）。
    #  ⇒ `T` を大きくして膨らみを 1.6% 以下に抑える（段 AC §2-1）。
    #    **これは緩和であって根治ではない**——根治は PC 側の独立測定の方であり、
    #    そちらを主とする。
    #
    if(DEFINED A1_P4_NET_TP_BYTES AND NOT "${A1_P4_NET_TP_BYTES}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RP_NET_TP_BYTES=${A1_P4_NET_TP_BYTES}U)
    endif()

    #
    #  `send_slave_config` の `host_cap`（既定 0＝出典どおり）。
    #  段7d で「1.4.x スレーブが host_cap を見て WLAN データを流すか決めている
    #  のではないか」という仮説を試すために外へ出した。**既定は変えない。**
    #
    if(DEFINED A1_P4_HOSTED_HOST_CAP AND NOT "${A1_P4_HOSTED_HOST_CAP}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RP_HOST_CAP=${A1_P4_HOSTED_HOST_CAP})
        message(STATUS
            "A1_P4_HOSTED_NET: send_slave_config の host_cap を "
            "${A1_P4_HOSTED_HOST_CAP} にしている（出典の既定は 0）")
    endif()

    if(A1_P4_HOSTED_NET_NO_RX)
        list(APPEND FMP3_COMPILE_DEFS P4HOSTED_NET_NO_RX=1)
        message(STATUS
            "A1_P4_HOSTED_NET: **negative control**（受信を netif へ渡さない構成）")
    endif()

    #
    #  `Req_GetMacAddress` の `mode`（＝`wifi_interface_t`）。
    #  **既定 0 = `WIFI_IF_STA`** で、これが出典の本流経路
    #  （`netif_esp_hosted.c:116` -> `rpc_wrap.c:849` 素通し）と同じ値である。
    #  1 = `WIFI_IF_AP` は **段7d の挙動**（SoftAP の MAC が返る）で、
    #  段7e の **E1-c negative control** 専用。**既定を変えない。**
    #
    #
    #  終了前に、繋がったまま明示的に切る（AP 側の association を解いて
    #  次の実行へ持ち越さない）。
    #
    #  【既定の変遷（記録する）】
    #    段7e: **既定 OFF**。E4 の実験として入口だけ作った。理由は
    #          「測っていないバイト列を既定にしない」——既定を ON にすると
    #          7e が実際に測ったバイナリと既定ビルドが食い違う。
    #    段7f: **既定 ON**。7e §6-2 で `reason=202` の交互が **AP 側の
    #          association の持ち越し**であることを実測で確定させ、
    #          clean stop ありの連続 4 回（run4/5/6/7）がすべて接続した。
    #          既定を変える前に、**既定 ON のツリーで CLEAN_STOP のフラグを
    #          渡さずに建てた `app_xip.bin` が 7e の実測バイナリと
    #          バイト同一**であることを確かめた（7f AC の F1-a）ので、
    #          「既定を変えたが、既定ビルドは 7e が測った物そのもの」と言える。
    #          さらに 7f の最終構成で連続 4 回の接続を実測した（F1-b）。
    #
    #  **OFF に戻すと 7d の「1 回おきに reason=202」が再発する**（7e §6-2）。
    #  戻すのは negative control のときだけにすること。
    #
    option(A1_P4_HOSTED_CLEAN_STOP
        "Disconnect STA cleanly at end of run (default ON since stage 7f)"
        ON)
    if(A1_P4_HOSTED_CLEAN_STOP)
        list(APPEND FMP3_COMPILE_DEFS RP_CLEAN_STOP=1)
        message(STATUS
            "A1_P4_HOSTED_NET: 終了前に STA を明示的に切る（既定 ON・段7f）")
    else()
        message(STATUS
            "A1_P4_HOSTED_NET: **clean stop を切っている**"
            "（段7d の『1 回おきに reason=202』が再発する構成・negative control 用）")
    endif()

    if(DEFINED A1_P4_HOSTED_MAC_IFACE AND NOT "${A1_P4_HOSTED_MAC_IFACE}" STREQUAL "")
        list(APPEND FMP3_COMPILE_DEFS RP_MAC_IFACE=${A1_P4_HOSTED_MAC_IFACE}U)
        message(STATUS
            "A1_P4_HOSTED_NET: Req_GetMacAddress の mode を "
            "${A1_P4_HOSTED_MAC_IFACE} にしている"
            "（0=WIFI_IF_STA が出典の本流／1=WIFI_IF_AP は 7d の挙動＝NC）")
    endif()

    #
    #  段 7f（F2）: データパスの実体を `rpc_probe.c` から括り出した。
    #    `net/p4hosted_net.c`    … 802.3 データパスの実体（netif <-> トランスポート）
    #    `net/p4hosted_netops.c` … netif の立ち上げ・DHCP 待ち・ping・TCP
    #    `../p4hosted_prt.c`     … 同期出力の小道具（probe と net の共用）
    #  **probe は判定専用の枠へ戻した**（`verdict()` を呼ぶのは probe だけ）。
    #
    set(A1_P4_HOSTED_NET_SOURCES
        ${_hnet_lwip}/sys_arch.c
        ${_hnet_lwip}/fmp3_lwip_pools.c
        ${A1_P4_REPO}/esp/p4hosted/net/netif_esp_hosted.c
        ${A1_P4_REPO}/esp/p4hosted/net/p4hosted_net.c
        ${A1_P4_REPO}/esp/p4hosted/net/p4hosted_netops.c
        ${A1_P4_REPO}/esp/p4hosted/p4hosted_prt.c
        ${A1_P4_REPO}/esp/p4shim/p4shim_misc.c
    )

    #
    #  段 7g: DNS の実体（`LWIP_RAND` の供給を含む）。**ON のときだけ**足す
    #  ——OFF のときに足すと `liblwip.a` 側に `dns_*` が無いのでリンクが通らないし、
    #  通ったとしても「使えない道具が入っている」だけである。
    #
    if(A1_P4_HOSTED_DNS)
        list(APPEND A1_P4_HOSTED_NET_SOURCES
            ${A1_P4_REPO}/esp/p4hosted/net/p4hosted_dns.c)
        list(APPEND FMP3_COMPILE_DEFS P4HOSTED_DNS=1)
        message(STATUS
            "A1_P4_HOSTED_NET: DNS を有効にしている"
            "（重ね書き lwipopts ＋ esp/lib/lwip_esp32p4_espidf_dns/liblwip.a）")
    endif()

    #  【段 P4-TCPSND】**実験構成であることを毎回申告する**（黙って速い／遅いを作らない）
    if(NOT "${A1_P4_HOSTED_TCP_SND}" STREQUAL "")
        message(STATUS
            "A1_P4_HOSTED_NET: **TCP 送信窓の実験構成**"
            " A1_P4_HOSTED_TCP_SND=${A1_P4_HOSTED_TCP_SND}"
            "（重ね書き esp/p4hosted/net/lwipopts_snd_${A1_P4_HOSTED_TCP_SND} ＋ "
            "esp/lib/lwip_esp32p4_espidf_snd_${A1_P4_HOSTED_TCP_SND}/liblwip.a）"
            " — **既定ではない。golden はこの経路を通らない**")
    endif()
endif()

#
#  hosted アプリ（`A1_P4_APPDIR=hosted`）は上の配線を要求する。
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "hosted" AND NOT A1_P4_HOSTED)
    message(FATAL_ERROR
        "A1_P4_APPDIR=hosted は -DA1_P4_HOSTED=ON を必要とする。")
endif()

#
#  `rpc_probe` は RPC の配線を要求する（片方だけ指定すると
#  「アプリはあるが ID ヘッダの照合が走らない」＝黙って古い値で焼く形になる）。
#
if(DEFINED A1_P4_APP AND A1_P4_APP STREQUAL "rpc_probe" AND NOT A1_P4_RPC)
    message(FATAL_ERROR
        "A1_P4_APP=rpc_probe は -DA1_P4_RPC=ON を必要とする。")
endif()

#
#  `A1_P4_APPDIR=eth` は Ethernet の配線を必要とする（方式(a) か seam のどちらか）。
#  片方だけ指定すると「アプリはあるが esp_eth も lwIP もリンクされない」＝
#  未定義シンボルの山になる。**どちらでもないなら configure で止める。**
#
if(DEFINED A1_P4_APP AND A1_P4_APPDIR STREQUAL "eth"
        AND NOT A1_P4_ETH AND NOT A1_P4_SEAM_ETH)
    message(FATAL_ERROR
        "A1_P4_APPDIR=eth は -DA1_P4_ETH=ON（方式(a)）か "
        "-DA1_P4_SEAM_ETH=ON（seam）のどちらかを必要とする。")
endif()


#
#  段6（2026-08-15）: core1 起床の呼出しを target 層で有効にするマクロ。
#
#  【ここで定義する理由＝実際に踏んだ罠】
#  呼び手 target_mprc_initialize() は **fmp3 ライブラリ**（`fmp3.dir/…/
#  target_kernel_impl.c.obj`）に入る。当初これを下の seam ブロックで
#  `target_compile_definitions(fmp PRIVATE …)` として渡していたが、
#  それは **`fmp`（実行ファイル）ターゲットにしか効かない**——結果、
#  `#ifdef TOPPERS_SEAM_P4_CORE1` のブロックが丸ごと消えたまま
#  「ビルドは成功し、起床コードは 1 命令も実行されない」イメージができた。
#  実機へ焼く前に `nm`（seam_p4_core1_* がシンボル表に無い）と
#  `objdump --disassemble=_kernel_target_mprc_initialize`
#  （chip_mprc_initialize への j 1 命令だけ）で捕まえた。
#  ⇒ **fmp3 と fmp の両方に届く FMP3_COMPILE_DEFS で渡す**
#    （add_subdirectory の前に置く必要がある）。
#
#  同じファイル内で `set_source_files_properties` のスコープ違いを 2 回
#  踏んでいる（ENTRY_MARK / CLK360 のコメント参照）。**これは 3 度目の同型**で、
#  今回はスコープが「ディレクトリ」ではなく「ターゲット」だった。
#
if(A1_P4_SEAM AND A1_P4_SEAM_CORE1 AND A1_P4_PRC_NUM GREATER 1)
    list(APPEND FMP3_COMPILE_DEFS TOPPERS_SEAM_P4_CORE1=1)
    set(A1_P4_SEAM_CORE1_ACTIVE ON)
else()
    set(A1_P4_SEAM_CORE1_ACTIVE OFF)
endif()

message(STATUS "a1-p4: target=${FMP3_TARGET} board=${A1_P4_BOARD}(${FMP3_BOARD}) "
               "PRC_NUM=${FMP3_PRC_NUM} "
               "app=${FMP3_APPLNAME} method_a=${A1_P4_METHOD_A} "
               "seam_core1=${A1_P4_SEAM_CORE1_ACTIVE}")

#
#  リンカスクリプト断片の探索路を **1 本だけ** 積む（上の A1_P4_LDFRAG_DIR）。
#  seam でない構成（方式(a)）は `esp32p4_fmp.ld` を使い INCLUDE を持たないので、
#  この -L は不要かつ無害である。
#
if(DEFINED A1_P4_LDFRAG_DIR)
    list(APPEND FMP3_LINK_OPTIONS -Wl,-L,${A1_P4_LDFRAG_DIR})
    message(STATUS "a1-p4: ld fragments from ${A1_P4_LDFRAG_DIR}")
endif()

add_subdirectory(fmp3/fmp3_core)

if(_a1_p4_test_ovr)
    #
    #  C-3 項目2（2026-08-15）: `fmp3/test_ovr/test_common1.cfg`（S3/LX6 と共有する
    #  override 版。banner+syslog のみで serial.cfg を意図的に含まない）を使うと、
    #  cfg 側は TNUM_PORT を定義しないのに、fmp3_core の
    #  `fmp3_add_syssvc()`（fmp3_core.cmake、P4 だけが通る経路——S3/LX6 の smp
    #  variant は fmp3_core の generic 「fmp」組立を使わず top-level CMakeLists.txt
    #  が自前の _seam_srcs で serial.c/serial_cfg.c を最初から積まない）が
    #  syssvc/serial.c・syssvc/serial_cfg.c を無条件に足すため、
    #  `spinib_table[TNUM_PORT]` の port1 初期化子（無条件、#if TNUM_PORT>=1 の
    #  ガードが無い）が SERIAL_SPN1 等未定義でビルド失敗する
    #  （fmp3_core は submodule なので fmp3_add_syssvc() 自体は書き換えない）。
    #  S3/LX6 と同じ扱いに揃えるため、この2ファイルだけを事後に外す
    #  （SOURCES ターゲットプロパティのフィルタ。fmp3_core 側は無改変）。
    #
    get_target_property(_a1_p4_fmp_srcs fmp SOURCES)
    list(FILTER _a1_p4_fmp_srcs EXCLUDE REGEX "/syssvc/serial(_cfg)?\\.c$")
    set_target_properties(fmp PROPERTIES SOURCES "${_a1_p4_fmp_srcs}")
endif()

if(A1_P4_TAB5_DEMO)
    #  fmp 本体へ足す（fmp3_core 側で作られたターゲットなので add_subdirectory の後）
    target_sources(fmp PRIVATE ${A1_P4_TAB5_DEMO_SOURCES})
    #
    #  チップ SIO（ポート 1）の 6 関数を chip_sio_* へ付け替える。chip_serial.c にだけ
    #  効かせる（serial.c と target_fput_log は sio_mux.c の sio_* を呼ぶ）。
    #  sio_isr / sio_initialize / sio_terminate は付け替えない（cfg と chip が直接使う）。
    #  set_source_files_properties はディレクトリスコープなので TARGET_DIRECTORY fmp。
    #
    set_source_files_properties(
        ${A1_P4_REPO}/fmp3/arch/riscv_gcc/esp32p4/chip_serial.c
        TARGET_DIRECTORY fmp
        PROPERTIES COMPILE_DEFINITIONS
            "sio_opn_por=chip_sio_opn_por;sio_cls_por=chip_sio_cls_por;sio_snd_chr=chip_sio_snd_chr;sio_rcv_chr=chip_sio_rcv_chr;sio_ena_cbr=chip_sio_ena_cbr;sio_dis_cbr=chip_sio_dis_cbr")
endif()

if(A1_P4_CLIC_INTR)
    #  fmp 本体へ足す（fmp3_core 側で作られたターゲットなので add_subdirectory の後）
    target_sources(fmp PRIVATE ${A1_P4_REPO}/esp/shim/esp_shim_intr_clic.c)
endif()

if(A1_P4_PSRAM)
    #  fmp 本体へ足す（fmp3_core 側で作られたターゲットなので add_subdirectory の後）
    target_sources(fmp PRIVATE ${A1_P4_PSRAM_SOURCES})
    #
    #  IDF 由来の `esp_rom_regi2c_esp32p4.c` は FMP3 の警告設定を満たさないので
    #  そこだけ緩める（段E-seam の `emac_periph.c` と同じ扱い）。
    #
    set_source_files_properties(
        ${A1_P4_REPO}/esp-idf/components/esp_rom/patches/esp_rom_regi2c_esp32p4.c
        TARGET_DIRECTORY fmp
        PROPERTIES COMPILE_OPTIONS "-w")
endif()

if(A1_TAB5_DISPLAY)
    target_sources(fmp PRIVATE ${A1_TAB5_DISPLAY_SOURCES})
endif()

if(A1_P4_TOUCH)
    target_sources(fmp PRIVATE ${A1_P4_TOUCH_SOURCES})
endif()

#
#  ----------------------------------------------------------------------------
#  段T5（2026-08-16）: M5GFX（描画層だけ）を別 OBJECT ライブラリで建てる
#  ----------------------------------------------------------------------------
#  `fmp`（C・カーネルのフラグ）へ .cpp を直接足さないのは、C++ のフラグが
#  C 側へ漏れる／C のフラグが C++ を壊す、の双方を避けるためである
#  （S3 側の `m5_gfx_objs` と同じ分け方）。
#
if(A1_P4_M5GFX_ACTIVE)
    #
    #  ---- M5GFX のうち「描画に要る TU」だけ ----
    #  **`platforms/esp32p4/` は入れない**（AC §2-1 の 4）。
    #  `platforms/esp32/` も入れない——Bus_SPI/Bus_I2C/Panel_CVBS 等は
    #  本構成では 1 つも参照されず、Panel_CVBS は**ガード無しの Xtensa
    #  インラインアセンブリ**を持つ（S3/LX6 側で既に踏んでいる）。
    #  `platforms/esp32/common.hpp`（**ヘッダ**）は使う——`delay`/`millis`/
    #  `heap_alloc` はすべて static inline なので、.cpp は要らない。
    #
    file(GLOB _p4gfx_m5_cpp
        ${_m5gfx_src}/lgfx/v1/*.cpp
        ${_m5gfx_src}/lgfx/v1/misc/*.cpp)
    file(GLOB _p4gfx_m5_c
        ${_m5gfx_src}/lgfx/Fonts/efont/*.c
        ${_m5gfx_src}/lgfx/Fonts/IPA/*.c
        ${_m5gfx_src}/lgfx/utility/*.c)

    #  M5GFX クラスを使う測定構成のときだけ M5GFX.cpp を足す
    if(A1_P4_GFX_M5GFX_CLASS)
        list(APPEND _p4gfx_m5_cpp ${_m5gfx_src}/M5GFX.cpp)
    endif()

    add_library(p4gfx_objs OBJECT
        ${_p4gfx_m5_cpp}
        ${_p4gfx_m5_c}
        #  panel 層は**要る 2 本だけ**を名指しする（glob だと Panel_M5HDMI・
        #  Panel_IT8951 等、Bus を要求する TU が入る）
        ${_m5gfx_src}/lgfx/v1/panel/Panel_Device.cpp
        ${_m5gfx_src}/lgfx/v1/panel/Panel_FrameBufferBase.cpp
        #  本 repo 側の継ぎ目
        ${_p4gfx_root}/p4gfx_panel_tab5.cpp
        ${_p4gfx_root}/p4gfx_api.cpp
        ${_p4gfx_root}/p4gfx_cxx_runtime.cpp)

    #
    #  ---- 段T7（2026-08-18）: M5Unified の API 面 ----
    #  足すのは **`m5/M5Unified/src/utility/Touch_Class.cpp` の 1 本だけ**
    #  （無改変・バイト同一。増分の未定義記号 0・追加 -I 1 本＝実測）。
    #  `M5Unified.cpp` / `Power_Class.cpp` は**足さない**（0x44 へ書くため。
    #  理由は上の A1_P4_M5UNIFIED ブロックのコメント）。
    #
    if(A1_P4_M5UNIFIED_ACTIVE)
        target_sources(p4gfx_objs PRIVATE
            ${_m5u_src}/utility/Touch_Class.cpp
            ${_p4m5u_root}/p4m5u_touch_tab5.cpp
            ${_p4m5u_root}/p4m5u_m5.cpp
            ${_p4m5u_root}/p4m5u_api.cpp)
        if(A1_P4_TAB5_DEMO)
            target_sources(p4gfx_objs PRIVATE ${A1_P4_REPO}/esp/demo_tab5/p4m5u_ext.cpp)
        endif()
        target_include_directories(p4gfx_objs PRIVATE
            ${_p4m5u_root}
            ${_m5u_src}
            ${A1_P4_REPO}/esp/p4touch
            #  `Touch_Class.hpp` -> `<M5GFX.h>` -> platforms/device.hpp が
            #  `__has_include(<driver/i2s_std.h>)` を試す。**この 1 本だけ**で
            #  足りることを実測で確かめた（外すとコンパイルが通らない／
            #  他の 12 本は外しても通る）。
            ${A1_P4_REPO}/esp-idf/components/esp_driver_i2s/include)
        if(A1_P4_M5U_NC_NOTOUCH)
            target_compile_definitions(p4gfx_objs PRIVATE P4M5U_NC_NOTOUCH=1)
            message(STATUS "a1-p4-m5u: **negative control** ITouch を張らない構成")
        endif()
        #
        #  段T8（2026-08-18）: **`p4gfx_objs` は `FMP3_COMPILE_DEFS` を受け取らない。**
        #  （このターゲットの DEFINES は `-DESP_PLATFORM=1` だけである＝実測。）
        #  ⇒ `P4TOUCH_IRQ` をここで明示的に渡さないと、C++ 側の
        #    `#if defined(P4TOUCH_IRQ)` が**黙って落ちる**。
        #
        #  **実際に踏んだ**: 最初の実機 run で `p4touch_irq_init()` が
        #  一度も呼ばれず（`irq_alloc_rc` が初期値 0x7FFFFFFF のまま）、
        #  ビルドもリンクも警告 1 つ出さずに通った。
        #  ⇒ 再発防止は**リンク時の相互参照**（`p4touch_irq.c` が
        #    `p4m5u_touch_uses_irq` を参照し、`p4m5u_touch_tab5.cpp` が
        #    `#if defined(P4TOUCH_IRQ)` の中だけでそれを定義する）。
        #    片側だけ立っていたら **undefined reference でリンクが落ちる**。
        #
        if(A1_P4_TOUCH_IRQ)
            target_compile_definitions(p4gfx_objs PRIVATE P4TOUCH_IRQ=1)
        endif()
    endif()

    target_include_directories(p4gfx_objs PRIVATE
        ${_p4gfx_root}
        ${_m5gfx_src}
        ${A1_P4_REPO}/esp/p4disp
        ${A1_P4_REPO}/esp/p4shim
        #  esp_lcd の公開ヘッダ（`p4disp_tab5.h` 経由では引かないが、
        #  上流が `__has_include` で試すので在ってよい）
        ${A1_P4_REPO}/esp-idf/components/esp_lcd/include
        ${P4GFX_IDF_INC})

    target_compile_definitions(p4gfx_objs PRIVATE
        #  M5GFX は `ESP_PLATFORM` で ESP 版の platform 層を選ぶ
        ESP_PLATFORM=1)
    if(A1_P4_GFX_M5GFX_CLASS)
        target_compile_definitions(p4gfx_objs PRIVATE P4GFX_USE_M5GFX_CLASS=1)
    endif()
    if(A1_P4_GFX_NC_NOFB)
        target_compile_definitions(p4gfx_objs PRIVATE P4GFX_NC_NOFB=1)
        message(STATUS "a1-p4-gfx: **negative control** FB を渡さない構成")
    endif()

    target_compile_options(p4gfx_objs PRIVATE
        -march=${FMP3_RISCV_MARCH} -mabi=${FMP3_RISCV_MABI}
        -O2 -g
        #  section 単位 GC を効かせる。M5GFX は CJK ビルトインフォントを
        #  同梱しており（efont cn/ja/kr/tw ＋ IPA）、落とせないと DROM に入らない。
        -ffunction-sections -fdata-sections
        #  __FILE__ をリポジトリ相対に畳む（golden のパス非依存化と同じ理由。
        #  本構成は golden を持たないが、作法を揃える）
        -fmacro-prefix-map=${A1_P4_REPO}/=
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-use-cxa-atexit>
        $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>
        #  上流のコードに FMP3 の警告設定を課さない（取込み物は無改変で使う）
        -w)

    #  最終 ELF へ（`fmp` は add_subdirectory(fmp3/fmp3_core) が作る実行ファイル）
    target_sources(fmp PRIVATE $<TARGET_OBJECTS:p4gfx_objs>)
    add_dependencies(fmp p4gfx_objs)

    #
    #  ---- H1-g: 上流のキャッシュ書き戻しの枝が**生きている**ことの監査 ----
    #  `Panel_FrameBufferBase.cpp:27-44` は `esp_cache.h` が見つかったときだけ
    #  weak な `Cache_WriteBack_Addr()` を定義し `LGFX_USE_CACHE_WRITEBACK_ADDR`
    #  を立てる。**見つからないと書き戻しが黙って消える**——P4 の外部メモリは
    #  L2 担当なので、PSRAM 上の FB が静かに壊れる（段v-2 §3-3 で踏んだ型）。
    #  ⇒ ビルドのたびに `nm` で確かめる（fail-closed）。
    #
    #
    #  置き方の注意（2 回踏んだ）:
    #    - OBJECT ライブラリには POST_BUILD を付けられない（CMake の制約）
    #    - `add_custom_command(TARGET fmp ...)` は **`fmp` を作った
    #      ディレクトリでしか書けない**（`fmp` は fmp3/fmp3_core が作る）
    #  ⇒ 独立した custom target にして `fmp` から依存させる。
    #    こうすると**リンクより前に**走り、落ちればビルドごと止まる（fail-closed）。
    #
    add_custom_target(p4gfx_cachewb_audit ALL
        COMMAND bash ${A1_P4_REPO}/cmake/a1_p4_gfx_cachewb_audit.sh
                $<TARGET_OBJECTS:p4gfx_objs>
        DEPENDS p4gfx_objs
        COMMAND_EXPAND_LISTS
        VERBATIM
        COMMENT "T5: 上流 M5GFX のキャッシュ書き戻しの枝が生きているかを nm で検査")
    add_dependencies(fmp p4gfx_cachewb_audit)

    #
    #  ---- 段T7 U7-1f/U7-1g: **0x44 へ書く経路が入っていない**ことの監査 ----
    #  Tab5 の 0x44 には P4=PWROFF_PLUSE（電源断）と P0=WLAN_PWR_EN が
    #  繋がっている。上流の M5 のコードは Tab5 を認識すると必ずここへ書く
    #  （`Power_Class::begin()` の `reg_array_0x44`・`M5GFX.cpp` の
    #   `reg_data_io2`）。**「呼ばないから大丈夫」ではなく、リンクされて
    #  いないことを機械で確かめる**（fail-closed。落ちればビルドが止まる）。
    #  判別力の実演は `python3 cmake/a1_p4_m5u_exp44_audit.py --selftest`。
    #
    #  オブジェクトは `p4gfx_objs` だけを渡す——上流の C++ TU が入るとしたら
    #  この OBJECT ライブラリ以外に置き場が無いためである（他は C の kernel）。
    #
    if(A1_P4_M5UNIFIED_ACTIVE)
        add_custom_target(p4m5u_exp44_audit ALL
            COMMAND ${CMAKE_COMMAND} -E env
                    A1_NM=${CMAKE_NM}
                    python3 ${A1_P4_REPO}/cmake/a1_p4_m5u_exp44_audit.py
                    ${CMAKE_BINARY_DIR}
                    $<TARGET_OBJECTS:p4gfx_objs>
            DEPENDS p4gfx_objs
            COMMAND_EXPAND_LISTS
            VERBATIM
            COMMENT "T7: 0x44（PWROFF/WLAN_PWR_EN）へ書く経路が入っていないかを検査")
        add_dependencies(fmp p4m5u_exp44_audit)
    endif()
endif()

if(A1_P4_SDIO)
    target_sources(fmp PRIVATE ${A1_P4_SDIO_SOURCES})
endif()
if(A1_P4_HOSTED)
    target_sources(fmp PRIVATE ${A1_P4_HOSTED_SOURCES})

    #
    #  ---- 段7d R1: cfg ID の前置 include（**7c の現行バグの根本原因**）----
    #
    #  `p4hosted_pools.c` は `kernel_cfg.h` を include せず、
    #  `#ifndef HOSTED_TSK1` … でフォールバック ID を持つ。ファイル自身の
    #  コメント（54-66 行）が「実機確認済み: 常にこのフォールバック値が
    #  そのままコンパイルされ使用される」と書いている。
    #
    #  **本 repo の cfg 採番はそのフォールバックと一致しない**
    #  （2026-08-16 実測。`-dM -E` でコンパイラが実際に使った値を採った）:
    #
    #      HOSTED_TSK1..8   フォールバック 2..9   / 生成 1..8   （8 本すべて +1 ずれ）
    #      HOSTED_SEM1..16  フォールバック 5..20  / 生成 3..18  （16 本すべて +2 ずれ）
    #      HOSTED_MTX*/DTQ*/ALM*/META_MTX        （一致）
    #
    #  **一致する群があることが一番危ない**——段E が `FMP3_ETH_*` で書いた
    #  とおりで、「動いているように見える」ので気付きにくい。
    #
    #  実害（7c §7-3 の「スレッドが走らない」の正体）:
    #    `_h_thread_create` はスロット i を確保して `act_tsk(HOSTED_TSK(i+1))`
    #    を撃つが、その値は**隣のタスク**（exinf=i+1）を指す。起きたタスクは
    #    `g_hosted_task_pool[i+1]`（未使用・`start_routine==NULL`）を見て
    #    何もせず `ext_tsk` する。**`act_tsk` は `E_OK` を返す**（対象タスクは
    #    実在して DORMANT だから）ので、**戻り値を見ても捕まらない**。
    #
    #  ⇒ 段E-seam と同じ対処: **生成された `kernel_cfg.h` を翻訳単位の先頭へ
    #     置いて、フォールバックを `#ifndef` で負けさせる**。cfg の並びが
    #     変わっても（7d は lwIP の cfg を足すので**必ず変わる**）自動で追随する。
    #
    #  効いていることの実測は `cmake/a1_p4_hosted_cfgid_audit.sh`
    #  （コンパイラが実際に使った値を `-dM -E` で採って全数突合せ）。
    #  set_source_files_properties は**ディレクトリスコープ**なので
    #  TARGET_DIRECTORY が要る（段4・段E で 3 回踏んだ罠）。
    #
    #
    #  **negative control**（既定 OFF）: 前置 include を**外す**版。
    #  これで (1) 監査 `a1_p4_hosted_cfgid_audit.sh` が rc=1 を返し、
    #  (2) 実機で `_h_thread_create` のスレッドが**走らなくなる**ことを実演する。
    #  無ければ「直った」が対処の効果なのか元から動いていたのか分からない。
    #
    option(A1_P4_HOSTED_NO_CFGID_FIX
        "Negative control: do NOT pre-include kernel_cfg.h into p4hosted_pools.c (stage 7d R1-3)"
        OFF)
    if(A1_P4_HOSTED_NO_CFGID_FIX)
        message(STATUS
            "A1_P4_HOSTED: **negative control**（cfg ID の前置 include を外した構成）")
    else()
        set_source_files_properties(
            ${A1_P4_REPO}/esp/p4hosted/p4hosted_pools.c
            TARGET_DIRECTORY fmp
            PROPERTIES COMPILE_OPTIONS "-include;kernel_cfg.h")
    endif()
endif()

if(A1_P4_HOSTED_NET)
    target_sources(fmp PRIVATE ${A1_P4_HOSTED_NET_SOURCES})

    #
    #  cfg ID の前置 include。`fmp3_lwip_pools.c` は段E と同じく
    #  `kernel_cfg.h` を include せずフォールバック値を持つ。
    #  **7d は cfg の並びが段E とも 7c とも違う**（`p4hosted.cfg` の後に
    #  `fmp3_lwip_pools.cfg` が来る）ので採番も違う。前置 include なら追随する。
    #  段7d の R1 で「ここを外すと隣のオブジェクトを掴む」ことを実測している。
    #
    set_source_files_properties(
        ${_hnet_lwip}/fmp3_lwip_pools.c
        TARGET_DIRECTORY fmp
        PROPERTIES COMPILE_OPTIONS "-include;kernel_cfg.h")
endif()

if(A1_P4_SEAM_ETH)
    #  fmp 本体へ足す（fmp3_core 側で作られたターゲットなので add_subdirectory の後）
    target_sources(fmp PRIVATE ${A1_P4_SEAM_ETH_SOURCES})

    #
    #  cfg ID の前置 include（方式(a) と同じ罠・同じ対処。下の A1_P4_ETH 節の
    #  長いコメントが正本）。`fmp3_eth_pools.c` / `fmp3_lwip_pools.c` は
    #  `kernel_cfg.h` を include せず `#ifndef` のフォールバック値を持つので、
    #  生成された `kernel_cfg.h` を翻訳単位の先頭へ置いて負けさせる。
    #  **seam では cfg の並びが方式(a) と違う**（`esp_shim_intr_clic.cfg` を
    #  先に読む）ため採番も違う。前置 include なら、その違いに自動で追随する
    #  ——ここを 2 パス採取でやっていたら、seam で必ず踏んでいた。
    #
    set_source_files_properties(
        ${_eth}/os/fmp3_eth_pools.c
        ${_eth}/lwip_port/fmp3_lwip_pools.c
        TARGET_DIRECTORY fmp
        PROPERTIES COMPILE_OPTIONS "-include;kernel_cfg.h")

    #
    #  IDF 由来の `emac_periph.c` だけは FMP3 の警告設定（`-Wall -Werror` 相当）に
    #  合わせて書かれていないので、警告をエラーにしない。**本 repo のコードには
    #  効かせたままにする**（ここだけソース単位で緩める）。
    #
    set_source_files_properties(
        ${A1_P4_REPO}/esp-idf/components/soc/esp32p4/emac_periph.c
        ${A1_P4_REPO}/esp-idf/components/esp_rom/patches/esp_rom_regi2c_esp32p4.c
        TARGET_DIRECTORY fmp
        PROPERTIES COMPILE_OPTIONS "-w")
endif()

if(A1_P4_ETH)
    #  fmp 本体へ足す（fmp3_core 側で作られたターゲットなので add_subdirectory の後）
    target_sources(fmp PRIVATE ${A1_P4_ETH_SOURCES})

    #
    #  【cfg ID の罠（移植元が 3 回踏んだところ）】
    #  fmp3_eth_pools.c / fmp3_lwip_pools.c は kernel_cfg.h を include せず、
    #  `#ifndef FMP3_LWIP_SEM1` … でフォールバック値を持っている。
    #  移植元（configure.rb+make）はこの 2 本を無改変で使うため、生成された
    #  kernel_cfg.h から ID を**採取して -D で注ぎ込み**、前後 2 回照合していた
    #  （`_build_eth_common.sh:164-192, 429-476`）。
    #
    #  **本 repo の cfg 採番はフォールバック値と一致しない**（2026-08-15 実測）:
    #      FMP3_LWIP_SEM1  生成 5  / フォールバック 21
    #      FMP3_LWIP_MTX1  生成 6  / フォールバック 12
    #      FMP3_LWIP_MBOX1 生成 1  / フォールバック 26
    #  （FMP3_ETH_* の方は偶然一致する。**一致する群があることが一番危ない**
    #    ——「動いているように見える」ので気付きにくい。）
    #  放置すると sys_arch が存在しない ID を触って実行時に壊れる。
    #
    #  ⇒ 2 パスの採取はせず、**生成された kernel_cfg.h を前置 include する**。
    #     kernel_cfg.h は `#define` だけの 94 行で型宣言を持たないので、
    #     翻訳単位の先頭に置いても安全である（実測）。`#ifndef` ガードにより
    #     フォールバックは自動的に負ける。
    #
    #  set_source_files_properties は**ディレクトリスコープ**なので、
    #  fmp（fmp3_core 側で作られた）へ届かせるには TARGET_DIRECTORY が要る
    #  （段4 §で同型の罠を踏んでいる）。
    #
    set_source_files_properties(
        ${_eth}/os/fmp3_eth_pools.c
        ${_eth}/lwip_port/fmp3_lwip_pools.c
        TARGET_DIRECTORY fmp
        PROPERTIES COMPILE_OPTIONS "-include;kernel_cfg.h")
endif()

if(_a1_p4_want_test_svc)
    #  test_svc.c は fmp3_core/syssvc/ に在り、check_point_prc()/check_ercd_error()/
    #  check_finish() の実体を持つ。sample1 は使わないので既定では足さない。
    #  svn ランナーの EXTRA_SOBJS="test_svc.o"（run_fmp_test.sh:26）に対応する。
    target_sources(fmp PRIVATE ${A1_P4_REPO}/fmp3/fmp3_core/syssvc/test_svc.c)
endif()

if(A1_P4_METHOD_A)
    #
    #  fmp の後に置く理由: cfg pass3(check) と同じく「全 obj が出来た後」でなければ
    #  archive に取りこぼしが出る。fmp のリンクが済んでいれば fmp3.dir / fmp.dir の
    #  obj は全て存在する。
    #  台本は CMake の .obj を書き換えない（staging へ複製してから objcopy する）。
    #
    #  `add_custom_command(TARGET fmp POST_BUILD)` は使えない——fmp は
    #  add_subdirectory(fmp3/fmp3_core) 側で作られた別ディレクトリのターゲットで、
    #  POST_BUILD は**同一ディレクトリで作られたターゲットにしか付けられない**
    #  （実測: "TARGET 'fmp' was not created in this directory."）。
    #  よって独立したターゲットにして add_dependencies で順序を付ける。
    #
    add_custom_target(p4_libfmp3 ALL
        COMMAND ${CMAKE_COMMAND} -E env
                OBJCOPY=${CMAKE_OBJCOPY} OBJDUMP=${CMAKE_OBJDUMP} AR=${CMAKE_AR}
                bash ${A1_P4_REPO}/cmake/a1_p4_make_libfmp3.sh
                     ${CMAKE_BINARY_DIR} ${CMAKE_BINARY_DIR}/libfmp3.a
        COMMENT "Building FMP3 static library for method (a) (libfmp3.a)"
        VERBATIM)
    add_dependencies(p4_libfmp3 fmp)
endif()

#
#  ----------------------------------------------------------------------------
#  段4: seam イメージ（xip/app_xip.bin）
#  ----------------------------------------------------------------------------
#  出力先を build/<preset>/xip/app_xip.bin にするのは **Xtensa 側と同じ場所**に
#  するため（scripts/preset-matrix-run.sh:207 がこのパスを見る）。
#
if(A1_P4_SEAM)
    #  app_desc スタブ（.appdesc セクション。ld が .flash_rodata 先頭へ KEEP 配置）
    target_sources(fmp PRIVATE ${A1_P4_REPO}/esp/boot/seam_p4_appdesc.c)

    #
    #  イメージのエントリ（ld の ENTRY(seam_p4_entry)）。RAM 常駐で、
    #  USJ へ 1 文字出してから toppers_start へ飛ぶ。
    #  「bootloader は jump したのに FMP3 が黙っている」ときに、**どちらが黙っているか**を
    #  切り分ける最小の証拠になる（S3 seam の flash_cache_init.c の xputc と同じ役割で、
    #  あちらも既定 ON・-DTOPPERS_XIP_BOOT_DIAG_QUIET で抑止という作法）。
    #  A1_P4_SEAM_ENTRY_MARK を空にすると印字コードごと消える（素の jump になる）。
    #
    #  値は **ASCII の数値**で渡す（既定 0x53='S'）。`'S'` のような文字リテラルは
    #  CMake→ninja→シェル→cpp の間で引用符が剥がれて `li t1, S`（未定義シンボル）に
    #  化けるため使わない。
    set(A1_P4_SEAM_ENTRY_MARK "0x53" CACHE STRING
        "ASCII code emitted to USB-Serial/JTAG at the seam entry before jumping to toppers_start (empty = no marker)")
    target_sources(fmp PRIVATE ${A1_P4_REPO}/esp/boot/seam_p4_entry.S)
    if(NOT A1_P4_SEAM_ENTRY_MARK STREQUAL "")
        #  `set_source_files_properties` は **ディレクトリスコープ**で、fmp は
        #  add_subdirectory(fmp3/fmp3_core) 側で作られた別ディレクトリのターゲットなので
        #  ここで設定しても届かない（実測: 定義が効かず印字コードごと消えた）。
        #  ⇒ target 単位で渡す。他のソースは SEAM_P4_ENTRY_MARK を参照しないので無害。
        target_compile_definitions(fmp PRIVATE SEAM_P4_ENTRY_MARK=${A1_P4_SEAM_ENTRY_MARK})
    endif()
    #
    #  段5（2026-08-15）: CPU クロックの昇圧（90MHz -> 360MHz）。
    #  seam には esp_clk_init() 相当を行う主体が居ないので、bootloader が残した
    #  90MHz のままカーネルが動く＝時間が 4 倍遅い（段4 §5 の実測）。
    #  既定 ON。**OFF にできる**ようにしてあるのは、昇圧前の状態を後からでも
    #  再現して比べられるようにするため（段5 の positive control は
    #  「昇圧前のイメージを同じ測定器で測ると 500ms 判定に落ちる」ことの実演）。
    #  実体と一次資料は esp/boot/seam_p4_clk.c。
    #
    option(A1_P4_SEAM_CLK360
        "Raise the ESP32-P4 CPU clock from the bootloader's 90MHz to 360MHz at the seam entry"
        ON)
    if(A1_P4_SEAM_CLK360)
        target_sources(fmp PRIVATE ${A1_P4_REPO}/esp/boot/seam_p4_clk.c)
        #  set_source_files_properties はディレクトリスコープなので target 単位で渡す
        #  （このファイル内で 2 回踏んでいる罠。上の ENTRY_MARK 参照）
        target_compile_definitions(fmp PRIVATE SEAM_P4_CLK360=1)
    endif()

    #
    #  段6（2026-08-15）: core1 起床（オプションの宣言は上の A1_P4_SEAM ブロック）。
    #  呼び出し側は target_mprc_initialize()（申告つき乖離）で、そちらは
    #  TOPPERS_SEAM_P4_CORE1 が定義されたときだけコードを持つ。
    #  **PRC_NUM=1 のときはリンクしない**——1 コア構成に「起こす主体」を入れても
    #  呼ばれないコードが増えるだけで、段5 の 1 コア実測との比較を濁す。
    #
    #  マクロ TOPPERS_SEAM_P4_CORE1 は **add_subdirectory の前**で
    #  FMP3_COMPILE_DEFS へ入れてある（fmp3 ライブラリ側にも届かせるため。
    #  上の A1_P4_SEAM_CORE1_ACTIVE のコメント参照）。ここではソースだけ足す。
    if(A1_P4_SEAM_CORE1_ACTIVE)
        target_sources(fmp PRIVATE
            ${A1_P4_REPO}/esp/boot/seam_p4_core1.c
            ${A1_P4_REPO}/esp/boot/seam_p4_core1_entry.S)
        #
        #  core1 が起きて実際に命令を実行したことの、カーネルを通らない直接の証拠
        #  （既定 0x43='C'）。core0 側の seam エントリの 'S' と同じ役割で、
        #  **既定 ON**にしてあるのは段6 でこれが切り分けに決定的だったため
        #  （「Processor 2 start. が出ない」ときに、core1 が起きていないのか
        #    起きた後で転んだのかを、これ 1 文字が分ける）。
        #  値は ASCII の数値で渡す（文字リテラルは引用符が剥がれる。
        #  seam_p4_entry.S の ENTRY_MARK で踏んだ罠）。空にすると印字ごと消える。
        #
        set(A1_P4_SEAM_CORE1_MARK "0x43" CACHE STRING
            "ASCII code emitted by core1 from RAM before jumping to toppers_start (empty = no marker)")
        if(NOT A1_P4_SEAM_CORE1_MARK STREQUAL "")
            target_compile_definitions(fmp PRIVATE SEAM_P4_CORE1_MARK=${A1_P4_SEAM_CORE1_MARK})
        endif()
    endif()

    #  診断用（既定 OFF）: flash XIP 側にも probe を置き、そこからも 1 文字出す。
    #  「制御は渡ったが flash から実行できていない」のか「flash も動いていて
    #  start.S の中で止まっている」のかを切り分ける。-DA1_P4_SEAM_FLASH_MARK=0x46 等。
    if(DEFINED A1_P4_SEAM_FLASH_MARK AND NOT A1_P4_SEAM_FLASH_MARK STREQUAL "")
        target_compile_definitions(fmp PRIVATE SEAM_P4_FLASH_MARK=${A1_P4_SEAM_FLASH_MARK})
    endif()

    #
    #  起動経路のトレース（診断専用・既定 OFF）。-DA1_P4_SEAM_TRACE=ON。
    #  fmp3_core / target 層を 1 バイトも変えずに「どこまで進んだか」を出すため、
    #  リンカの --wrap で呼出しを横取りする（詳細 esp/boot/seam_p4_trace.c）。
    #
    option(A1_P4_SEAM_TRACE "Trace the seam boot path with --wrap markers (diagnostic only)" OFF)
    if(A1_P4_SEAM_TRACE)
        target_sources(fmp PRIVATE ${A1_P4_REPO}/esp/boot/seam_p4_trace.c)
        foreach(_w hardware_init_hook software_init_hook _kernel_target_mprc_initialize
                   sta_ker _kernel_target_initialize sio_initialize target_fput_log
                   _kernel_barrier_sync)
            target_link_options(fmp PRIVATE -Wl,--wrap=${_w})
        endforeach()
    endif()

    #  esptool は idf5.5 の python 環境から（Xtensa 側 CMakeLists.txt:4045-4051 と同じ選び方）
    file(GLOB _a1_p4_pys $ENV{HOME}/tools/espressif/python_env/idf5.5_py3.*_env/bin/python)
    if(NOT _a1_p4_pys)
        message(FATAL_ERROR "idf5.5 python (esptool) が見つからない")
    endif()
    list(SORT _a1_p4_pys)
    list(GET _a1_p4_pys -1 A1_P4_ESPTOOL_PY)

    set(A1_P4_XIP_BIN ${CMAKE_BINARY_DIR}/xip/app_xip.bin)
    add_custom_command(
        OUTPUT ${A1_P4_XIP_BIN}
        COMMENT "P4 seam: elf2image + bootloader 要件の検査 -> xip/app_xip.bin"
        COMMAND ${CMAKE_COMMAND} -E env PY=${A1_P4_ESPTOOL_PY}
                bash ${A1_P4_REPO}/cmake/a1_p4_seam_image.sh
                     $<TARGET_FILE:fmp> ${A1_P4_XIP_BIN}
        DEPENDS fmp ${A1_P4_REPO}/cmake/a1_p4_seam_image.sh
        VERBATIM)
    add_custom_target(app_xip ALL DEPENDS ${A1_P4_XIP_BIN})
endif()
