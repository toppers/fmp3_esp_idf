#
#  A1 段階3+4: seam 最終ELF の XIP 2パス PADDR 自己整合リンク（cmake -P ドライバ）
#
#  classic `esp/boot/build_seam_s3_smp_esp32s3.sh` の [D][E][F] を CMake から
#  そのまま写す。目的は app_xip.bin を classic golden とバイト同一に出すこと。
#
#  呼び出し（repo-root CMakeLists.txt の add_custom_command から）:
#    cmake -DGCC=<xtensa gcc> -DPY=<idf5.5 python> -DREPO=<repo root>
#          -DSTAGE=<build/xip 出力ディレクトリ>
#          -DLIBFMP3=<libfmp3.a のパス>
#          -DCONSUMER_OBJS=<seam_objs+seam_start の .obj を ; 連結したリスト>
#          -DFLASHCACHE_SRC=<esp/boot/flash_cache_init.c>
#          [-DA1_POISON_PADDR=<hex offset>]   # positive control 用（pass2 PADDR を意図的にずらす）
#          [-DA1_POISON_BANNER=1]             # 予備（未使用）
#          -P cmake/a1_xip_build.cmake
#
#  リンク対象オブジェクトの順序は classic の `ls objs/*.o | grep -v cfg1_out`
#    （en_US.UTF-8 collation）に一致させる必要がある。CMake の file(GLOB) は
#    byte-wise sort（C locale 相当）で syslog.o/sys_manage.o の前後が入れ替わり
#    リンク順＝出力バイトが変わるため、bash の ls をそのまま使う。
#

#  ---- 引数チェック ----
foreach(v GCC PY REPO STAGE LIBFMP3 CONSUMER_OBJS FLASHCACHE_SRC)
  if(NOT DEFINED ${v})
    message(FATAL_ERROR "a1_xip_build: 必須引数 ${v} が未定義")
  endif()
endforeach()

#  ---- チップ依存パラメタ（A1_CHIP で切替。既定 esp32s3＝従来動作） ----
if(NOT DEFINED A1_CHIP)
  set(A1_CHIP esp32s3)
endif()
if(A1_CHIP STREQUAL "esp32s3")
  set(A1_XIP_LD  "${REPO}/fmp3/target/esp32s3_devkitc_gcc/esp32s3_xip.ld")
  set(A1_ROMLDS  esp32s3.rom.ld esp32s3.rom.api.ld esp32s3.rom.libc.ld
                 esp32s3.rom.libgcc.ld esp32s3.rom.newlib.ld esp32s3.rom.version.ld)
  set(A1_FLASH_FREQ 80m)
  set(A1_FLASH_SIZE 16MB)
  set(A1_TWO_PASS   ON)   # 2パス PADDR 自己整合（flash_cache_init.o あり）
elseif(A1_CHIP STREQUAL "esp32")
  set(A1_XIP_LD  "${REPO}/fmp3/target/esp32_devkitc_gcc/esp32_xip.ld")
  set(A1_ROMLDS  esp32.rom.ld esp32.rom.api.ld esp32.rom.libc-funcs.ld
                 esp32.rom.libgcc.ld esp32.rom.newlib-data.ld esp32.rom.newlib-nano.ld)
  set(A1_FLASH_FREQ 40m)
  set(A1_FLASH_SIZE 4MB)
  set(A1_TWO_PASS   OFF)  # 単パス（esp32_xip.ld が IROM/DROM を固定・flash_cache_init.o 無し）
else()
  message(FATAL_ERROR "a1_xip_build: A1_CHIP は esp32s3 か esp32 のみ（指定=${A1_CHIP}）")
endif()

#  ---- 段階6c: ld 上書き（variant 依存）----
#  LX6-wifi は esp32_xip_wifi.ld（フルDRAM版）＋ rom ld の末尾が
#  esp32.rom.newlib-nano.blexip.ld（.ld でなく .blexip.ld）。S3-BLE は標準 rom ld に
#  bt_funcs.ld / peripherals.ld を追加（下の A1_EXTRA_TSCRIPTS）。
#    A1_XIP_LD_OVERRIDE   : xip.ld のフルパス（未指定なら chip 既定）
#    A1_ROMLDS_OVERRIDE   : rom ld 名の '@@' 連結（未指定なら chip 既定）
#    A1_EXTRA_TSCRIPTS    : rom ld の後に足す -Wl,-T 対象の '@@' 連結
#                           （esp/ld で解決される名前でもフルパスでも可）
if(DEFINED A1_XIP_LD_OVERRIDE AND NOT A1_XIP_LD_OVERRIDE STREQUAL "")
  set(A1_XIP_LD "${A1_XIP_LD_OVERRIDE}")
endif()
if(DEFINED A1_ROMLDS_OVERRIDE AND NOT A1_ROMLDS_OVERRIDE STREQUAL "")
  string(REPLACE "@@" ";" A1_ROMLDS "${A1_ROMLDS_OVERRIDE}")
endif()
set(A1_EXTRA_T "")
if(DEFINED A1_EXTRA_TSCRIPTS AND NOT A1_EXTRA_TSCRIPTS STREQUAL "")
  string(REPLACE "@@" ";" A1_EXTRA_T "${A1_EXTRA_TSCRIPTS}")
endif()

#  positive control 用: elf2image の flash_freq を差し替える（イメージヘッダの
#  バイトが変わる＝比較ハーネスが always-pass でないことの実演。LX6 で使う）。
if(DEFINED A1_POISON_FREQ)
  message(STATUS "a1_xip_build: POISON 有効 flash_freq ${A1_FLASH_FREQ} -> ${A1_POISON_FREQ}")
  set(A1_FLASH_FREQ "${A1_POISON_FREQ}")
endif()

set(OBJDIR "${STAGE}/objs")

#  execute_process ラッパ（rc!=0 で FATAL、ログ採取）
function(run LABEL)
  cmake_parse_arguments(A "" "WORKDIR;OUTVAR;LOGFILE" "CMD" ${ARGN})
  if(NOT A_WORKDIR)
    set(A_WORKDIR "${STAGE}")
  endif()
  execute_process(
    COMMAND ${A_CMD}
    WORKING_DIRECTORY "${A_WORKDIR}"
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE  _err
    RESULT_VARIABLE _rc)
  if(A_LOGFILE)
    file(WRITE "${A_LOGFILE}" "${_out}${_err}")
  endif()
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "a1_xip_build: ${LABEL} 失敗 (rc=${_rc})\n--- stdout ---\n${_out}\n--- stderr ---\n${_err}")
  endif()
  if(A_OUTVAR)
    set(${A_OUTVAR} "${_out}" PARENT_SCOPE)
  endif()
endfunction()

#  ---- ステージング: 全 .o を objs/ に classic と同じ basename で並べる ----
file(REMOVE_RECURSE "${OBJDIR}")
file(MAKE_DIRECTORY "${OBJDIR}")

#  (1) libfmp3.a を展開（メンバ名は <base>.c.obj / <base>.S.obj）→ <base>.o に改名
run("ar x libfmp3.a"
    WORKDIR "${OBJDIR}"
    CMD ${CMAKE_COMMAND} -E env "AR_UNUSED=1"
        bash -c "ar x '${LIBFMP3}'")
#  fail-closed: basename 衝突は「黙って上書き」＝リンク対象が glob 順の偶然で
#    決まる（M5GFX の Bus_Parallel8.cpp のように同名 TU が複数ディレクトリに実在
#    する）。どちらが生き残るかが CMake 内部の列挙順に依存するのは検証不能なので、
#    衝突を検出したら必ず落とす。回避は「消費側の列挙を衝突しない集合に絞る」
#    （CMakeLists.txt の m5 分岐参照）であって、上書きに任せることではない。
set(_staged_names "")   # 既に配置済みの <base>.o
set(_staged_srcs  "")   # その供給元（診断メッセージ用・_staged_names と同順）

function(a1_stage_claim name src)
  list(FIND _staged_names "${name}" _idx)
  if(NOT _idx EQUAL -1)
    list(GET _staged_srcs ${_idx} _prev)
    message(FATAL_ERROR
      "a1_xip_build: ステージング basename 衝突: '${name}'\n"
      "  既存: ${_prev}\n"
      "  新規: ${src}\n"
      "同名オブジェクトを 1 ディレクトリへ集める方式のため、どちらか一方しか"
      "リンクされない（従来は黙って上書きしていた）。消費側のソース列挙から"
      "不要な方を除外すること。")
  endif()
  list(APPEND _staged_names "${name}")
  list(APPEND _staged_srcs  "${src}")
  set(_staged_names "${_staged_names}" PARENT_SCOPE)
  set(_staged_srcs  "${_staged_srcs}"  PARENT_SCOPE)
endfunction()

file(GLOB _members "${OBJDIR}/*.obj")
foreach(m ${_members})
  get_filename_component(_bn "${m}" NAME)
  string(REGEX REPLACE "\\.(c|cpp|S)\\.obj$" ".o" _nn "${_bn}")
  if(_nn STREQUAL _bn)
    message(FATAL_ERROR "a1_xip_build: 予期しないメンバ名 ${_bn}")
  endif()
  a1_stage_claim("${_nn}" "libfmp3.a(${_bn})")
  file(RENAME "${m}" "${OBJDIR}/${_nn}")
endforeach()

#  (2) 消費側オブジェクト（seam_objs + seam_start [+ m5 の C++ obj]）をコピー・改名
foreach(o ${CONSUMER_OBJS})
  get_filename_component(_bn "${o}" NAME)
  string(REGEX REPLACE "\\.(c|cpp|S)\\.obj$" ".o" _nn "${_bn}")
  if(_nn STREQUAL _bn)
    message(FATAL_ERROR "a1_xip_build: 予期しない消費側obj名 ${_bn}")
  endif()
  a1_stage_claim("${_nn}" "${o}")
  file(COPY_FILE "${o}" "${OBJDIR}/${_nn}")
endforeach()

#  (3) cfg1_out が紛れていないことを保証（classic は grep -v cfg1_out で除外）
if(EXISTS "${OBJDIR}/cfg1_out.o")
  message(FATAL_ERROR "a1_xip_build: cfg1_out.o がステージングに存在（リンク対象外のはず）")
endif()

#  ---- (4) C-1: 重複グローバル定義の監査（2026-07-29・fail-closed）----
#
#  **なぜ basename 衝突検査だけでは足りないのか**
#  (1)(2) の `a1_stage_claim` が捕まえるのは「同じ**ファイル名**が 2 つ」だけである。
#  **別名のファイルが同じ記号を定義している**のは素通りする。しかも下の link_xip は
#  `-Wl,--allow-multiple-definition` を**常に**付けているので、ld も黙る
#  （先に現れた定義を採るだけ。順序は `ls objs/*.o` のアルファベット順）。
#  ⇒ 「リンクログに multiple definition が 0 件」は多重定義については**無情報**。
#
#  合成構成（m5＋Wi-Fi）は m5 ミニシムの 36 記号を `#ifndef M5_USE_ESP_SHIM` で
#  落として esp/shim へ一本化している。そのゲートを 1 本付け忘れても現状は
#  黙って通り、どちらが生き残るかは**ファイル名の綴り次第**になる。ここを塞ぐ。
#
#  許容リストは cmake/a1_dupsym_allow.txt（根拠を 1 件ずつ書くこと。丸呑み禁止）。
#
#  実行位置は link_xip() の直前（下の a1_dupsym_audit()）。ここ（ステージング直後）
#  ではない。理由: S3 は 2 パスで、`flash_cache_init.o` が **pass1 の直前に objs/ へ
#  追加される**。ステージング直後に監査すると、**その 1 個だけ検査対象から漏れる**
#  （実測 2026-07-29: 同じ構成で .o が 44 個 対 45 個になった）。
#  ⇒ **「実際にリンクされる集合」と監査対象を一致させる。**
string(REGEX REPLACE "gcc$" "nm" A1_NM "${GCC}")
if(NOT EXISTS "${A1_NM}")
  message(FATAL_ERROR
    "a1_xip_build: nm が見つからない: ${A1_NM}（GCC=${GCC} から導出）\n"
    "重複定義監査を飛ばして先へ進むことはしない（検査が走らなかったことを合格にしない）。")
endif()

function(a1_dupsym_audit LABEL)
  run("重複グローバル定義の監査 (${LABEL})"
      WORKDIR "${STAGE}"
      OUTVAR _dupsym_out
      LOGFILE "${STAGE}/dupsym_audit-${LABEL}.log"
      CMD bash "${REPO}/cmake/a1_dupsym_audit.sh"
          "${A1_NM}" "${OBJDIR}" "${REPO}/cmake/a1_dupsym_allow.txt")
  string(STRIP "${_dupsym_out}" _dupsym_out)
  message(STATUS "a1_xip_build: [${LABEL}] ${_dupsym_out}")
endfunction()

#  ---- (5) A-6: リンクされる .a の「キュー写像先」監査（2026-08-03・T-5）----
#
#  **なぜ .o の監査（上の a1_dupsym_audit）だけでは足りないのか**
#  上の監査が見るのは「今このツリーのソースから作った .o」だけである。
#  事前生成の書庫（`esp/lib/**.a`＝`build_{sdspi,i2s,bt_hal,…}_lib_espidf_*.sh` が
#  作る）は **1 バイトも見ていない**。ところが実害が出た経路はまさに
#  「**古い .a を使い回した**」であり（H4＝`非公開作業記録/20260803-lx6-sd-h4/`）、
#  同じ検査は**ビルドスクリプトの末尾**＝**その .a を作り直したときだけ**走る。
#  ⇒ **検査が走る時刻と事故の時刻が噛み合っていない。**
#
#  ⇒ ここ（リンク直前）へ移す。**「作り直していないから走らなかった」を無くす。**
#    規則（allow / require）は `cmake/a1_libmap_allow.txt` に**理由つきで**成文化する
#    （`a1_dupsym_allow.txt` と同じ流儀）。
#
#  fail-closed: 規則ファイルが無い／nm が失敗した／`-l` の実体を解決できなかった／
#    `-l` が在るのに書庫を 1 つも解決できなかった、はいずれも**落とす**。
function(a1_libmap_audit LABEL)
  #  リンク群（-L / -l / -Wl,…）を 1 行 1 トークンでファイルへ落として渡す。
  set(_grp "")
  foreach(t ${A1_LIBGROUP})
    string(APPEND _grp "${t}\n")
  endforeach()
  file(WRITE "${STAGE}/libmap_group-${LABEL}.txt" "${_grp}")
  run(".a 写像先の監査 (${LABEL})"
      WORKDIR "${STAGE}"
      OUTVAR _libmap_out
      LOGFILE "${STAGE}/libmap_audit-${LABEL}.log"
      CMD bash "${REPO}/cmake/a1_libmap_audit.sh"
          "${A1_NM}" "${STAGE}/libmap_group-${LABEL}.txt"
          "${REPO}/cmake/a1_libmap_allow.txt" "${REPO}")
  string(STRIP "${_libmap_out}" _libmap_out)
  message(STATUS "a1_xip_build: [${LABEL}] ${_libmap_out}")
endfunction()

#  ---- (5b) フェーズ1 1-4: spinlock_acquire/release 非リンクの監査（2026-08-06）----
#
#  esp/bt/bt_shim.c の段20 2段CAS（owner=0への正規化）は「IDFの
#  spinlock_acquire/release が実際にリンクへ混ざっていない」ことに依存する
#  （cmake/a1_spinlock_audit.sh 冒頭コメント参照）。走らなかったことを
#  合格にしない＝a1_dupsym_audit/a1_libmap_audit と同じくリンク直前・毎回。
function(a1_spinlock_audit LABEL)
  set(_grp "")
  foreach(t ${A1_LIBGROUP})
    string(APPEND _grp "${t}\n")
  endforeach()
  file(WRITE "${STAGE}/spinlock_group-${LABEL}.txt" "${_grp}")
  run("spinlock非リンクの監査 (${LABEL})"
      WORKDIR "${STAGE}"
      OUTVAR _spinlock_out
      LOGFILE "${STAGE}/spinlock_audit-${LABEL}.log"
      CMD bash "${REPO}/cmake/a1_spinlock_audit.sh"
          "${A1_NM}" "${OBJDIR}" "${STAGE}/spinlock_group-${LABEL}.txt")
  string(STRIP "${_spinlock_out}" _spinlock_out)
  message(STATUS "a1_xip_build: [${LABEL}] ${_spinlock_out}")
endfunction()

#  ---- (5c) フェーズ3 段3-3: 「この構成では露出しない」の検査（2026-08-06）----
#
#  cmake/a1_xcore_notlinked.conf に挙げた記号は「2 コアで安全な実装を持たないが、
#  この構成ではリンクされないので露出しない」と主張している箇所である。
#  その主張はリンカが落とすことに依存しており、呼び出しが 1 つ増えた瞬間に崩れる。
#  上の 3 監査と違い**リンク後の ELF** を見る（.o を見ると必ず在るので常に FAIL）。
#  そのため link_xip の末尾で呼ぶ。
function(a1_xcore_notlinked_audit LABEL)
  #  コア数が届かないことを「1 コア」と読み替えない。
  #  読み替えると、配線を間違えた 2 コアビルドが SKIP して合格に見える——
  #  段15・段3-1 で 2 度踏んだ「値が届かず、誰も文句を言わない」型そのもの。
  #  driver は cmake -P で走るので、未定義変数は黙って空文字になる。
  if(NOT DEFINED A1_AUDIT_PRC_NUM OR "${A1_AUDIT_PRC_NUM}" STREQUAL "")
    message(FATAL_ERROR
      "a1_xip_build: A1_AUDIT_PRC_NUM が driver へ届いていない。"
      "xcore非リンク監査はコア数が分からないと判定できない（1 と仮定しない）。"
      "CMakeLists.txt の add_custom_command に -DA1_AUDIT_PRC_NUM=... が在るか確認すること。")
  endif()
  set(_prc "${A1_AUDIT_PRC_NUM}")
  run("xcore非リンクの監査 (${LABEL})"
      WORKDIR "${STAGE}"
      OUTVAR _xnl_out
      LOGFILE "${STAGE}/xcore_notlinked_audit-${LABEL}.log"
      CMD bash "${REPO}/cmake/a1_xcore_notlinked_audit.sh"
          "${A1_NM}" "${STAGE}/${LABEL}"
          "${REPO}/cmake/a1_xcore_notlinked.conf" "${_prc}")
  string(STRIP "${_xnl_out}" _xnl_out)
  message(STATUS "a1_xip_build: [${LABEL}] ${_xnl_out}")
endfunction()

#  BL-C-2（2026-08-11）: カーネルメモリプールの freelist へ到達しないことの監査。
#  既定メモリプールは二重解放で freelist に自己循環ができ、サイズ不一致の要求で
#  alloc_mempool の走査が無限ループする（free_mempool() のコメントが自ら開示。
#  ガードは意図的に無い）。本ポートは mpksz==0 なので到達経路が無い——という
#  主張を、**リンク済み ELF の実バイト**で毎ビルド確認する。
#  この確認は 2026-08-05 と 2026-08-11 に 2 度手作業で行われた。3 度目を人手で
#  やらないために機械化する。詳細は cmake/a1_mempool_unreachable_audit.sh 冒頭。
function(a1_mempool_unreachable_audit LABEL)
  if(A1_ALLOW_MEMPOOL)
    #  意図的にプールを使うと決めたビルド。飛ばしたことを**明示**する
    #  （「検査が走らなかった」と「検査が通った」を区別できるようにする）。
    message(STATUS
      "a1_xip_build: [${LABEL}] mempool到達性監査: SKIP（A1_ALLOW_MEMPOOL=ON。"
      "BL-C-2 の二重解放は別途確認すること）")
    return()
  endif()
  string(REGEX REPLACE "nm$" "objdump" _a1_objdump "${A1_NM}")
  run("mempool到達性の監査 (${LABEL})"
      WORKDIR "${STAGE}"
      OUTVAR _mpk_out
      LOGFILE "${STAGE}/mempool_unreachable_audit-${LABEL}.log"
      CMD bash "${REPO}/cmake/a1_mempool_unreachable_audit.sh"
          "${A1_NM}" "${_a1_objdump}" "${STAGE}/${LABEL}")
  string(STRIP "${_mpk_out}" _mpk_out)
  message(STATUS "a1_xip_build: [${LABEL}] ${_mpk_out}")
endfunction()

#  ---- (5e) A-2（2026-08-14）: LX6 の ROM 予約 DRAM とアプリ .bss の重なり監査 ----
#
#  無印ESP32(LX6) の flash-XIP ld は ROM 予約 SRAM1（0x3FFE0000〜）をアプリの
#  .bss へ配る。2026-08-13（e3ce805）に `g_ticks_per_us`(0x3ffe01e0) が
#  アプリ変数に踏まれて `ets_delay_us` が壊れる欠陥が実機で確定した
#  （非公開作業記録/20260813-lx6-i2c-hang/）。あの直しは 1 語への依存を外しただけで、
#  **重なりそのものは残っている**。次に「重なり域の ROM データを読む ROM 関数」が
#  リンクされたとき、誰も気付かないまま同じ形の欠陥が入る。
#  ⇒ 「(a) その ROM 関数が参照されている」かつ「(b) その語がこの ELF の .bss/.data に
#  実際に載っている」の両方が成り立つ組合せを、リンク後の ELF で毎回測る。詳細は
#  cmake/a1_lx6_romdata_audit.sh 冒頭・非公開作業記録/20260814-lx6-rom-deps/README.md。
function(a1_lx6_romdata_audit LABEL)
  run("ROMデータ重なりの監査 (${LABEL})"
      WORKDIR "${STAGE}"
      OUTVAR _romd_out
      LOGFILE "${STAGE}/lx6_romdata_audit-${LABEL}.log"
      CMD bash "${REPO}/cmake/a1_lx6_romdata_audit.sh"
          "${A1_NM}" "${STAGE}/${LABEL}"
          "${REPO}/cmake/a1_lx6_romdata.conf" "${A1_CHIP}")
  string(STRIP "${_romd_out}" _romd_out)
  message(STATUS "a1_xip_build: [${LABEL}] ${_romd_out}")
endfunction()

#  ---- link_xip: classic の link_xip() をそのまま ----
#  OBJS2 = `ls objs/*.o | grep -v cfg1_out`（en_US.UTF-8 collation）を bash で取得。
set(ROMLD_FLAGS "")
foreach(l ${A1_ROMLDS})
  list(APPEND ROMLD_FLAGS "-Wl,-T,${l}")
endforeach()
#  variant 追加の -T（S3-BLE の bt_funcs.ld / peripherals.ld 等）。rom ld の直後に置く。
foreach(l ${A1_EXTRA_T})
  list(APPEND ROMLD_FLAGS "-Wl,-T,${l}")
endforeach()

#  wifi バリアント用リンク追加引数（blob group リンク・-u・-L）。
#  A1_LINK_UFLAGS = -Wl,-u,... 群（rom ld の後、-Map の前＝classic 位置）
#  A1_LINK_LIBGROUP = -L.../-Wl,--start-group ... --end-group 群（$OBJS2 の後、-lgcc の前）
#  いずれも ';' 連結で受け取り、未定義なら空（smp/lx6 は従来どおり）。
#  '@@' 区切りで受け取り ';'（CMake リスト）へ戻す（CMakeLists 側コメント参照）。
set(A1_UFLAGS "")
if(DEFINED A1_LINK_UFLAGS)
  string(REPLACE "@@" ";" A1_UFLAGS "${A1_LINK_UFLAGS}")
endif()
set(A1_LIBGROUP "")
if(DEFINED A1_LINK_LIBGROUP)
  string(REPLACE "@@" ";" A1_LIBGROUP "${A1_LINK_LIBGROUP}")
endif()

function(link_xip OUTELF)
  #  C-1: 実際にリンクされる objs/ の集合に対して重複グローバル定義を監査する
  #   （`-Wl,--allow-multiple-definition` が下で常在するので、ld は捕まえない）。
  a1_dupsym_audit("${OUTELF}")
  #  A-6: 実際にリンクされる書庫（事前生成の .a・blob）の写像先を監査する
  #   （上の監査は .o しか見ない。事故は「古い .a を使い回した」側で起きた）。
  a1_libmap_audit("${OUTELF}")
  #  フェーズ1 1-4: esp/bt/bt_shim.c の段20 2段CASが前提とする
  #   「spinlock_acquire/release 非リンク」を実際のリンク集合で確認する。
  a1_spinlock_audit("${OUTELF}")
  #  classic と同一の ls 順でオブジェクト列を得る。
  #  LC_ALL を固定する: bash のグロブ展開(objs/*.o)も ls のソートも LC_COLLATE に
  #    依存し、C.UTF-8 と en_US.UTF-8 で syslog.o/sys_manage.o の順が逆転する。
  #    golden は en_US.UTF-8 で採取したので、環境非依存にするため明示固定する
  #    （レビュー指摘・2026-07-20。CMakePresets の seam-base environment でも固定）。
  execute_process(
    COMMAND bash -c "export LC_ALL=en_US.UTF-8; ls objs/*.o | grep -v cfg1_out"
    WORKING_DIRECTORY "${STAGE}"
    OUTPUT_VARIABLE _ls
    RESULT_VARIABLE _rc
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "a1_xip_build: ls objs 失敗")
  endif()
  string(REPLACE "\n" ";" _objlist "${_ls}")
  string(REGEX REPLACE "\\.elf$" ".map" _map "${OUTELF}")
  #  classic の link_xip() を写す。wifi は -u 群（rom ld 後）と blob group（obj 後）を
  #  挟む。空変数を CMD に混ぜると空引数 "" が gcc に渡り得るので、リストを段階的に
  #  組んでから run へ渡す（空要素は入れない）。
  set(_cmd ${GCC} -nostdlib -mlongcalls -Wl,--gc-sections
           -Wl,--allow-multiple-definition
           -Wl,-T,${A1_XIP_LD}
           -L${REPO}/esp/ld ${ROMLD_FLAGS})
  if(NOT A1_UFLAGS STREQUAL "")
    list(APPEND _cmd ${A1_UFLAGS})
  endif()
  list(APPEND _cmd -Wl,-Map=${_map} -o ${OUTELF} ${_objlist})
  if(NOT A1_LIBGROUP STREQUAL "")
    list(APPEND _cmd ${A1_LIBGROUP})
  endif()
  list(APPEND _cmd -lgcc -lc)
  run("link_xip ${OUTELF}"
      LOGFILE "${STAGE}/${OUTELF}.link.log"
      CMD ${_cmd})
  if(NOT EXISTS "${STAGE}/${OUTELF}")
    message(FATAL_ERROR "a1_xip_build: ${OUTELF} が生成されなかった")
  endif()
  #  段3-3: リンク結果に対してしか撃てない監査。ELF が出来た直後に走らせる。
  a1_xcore_notlinked_audit("${OUTELF}")
  a1_mempool_unreachable_audit("${OUTELF}")
  a1_lx6_romdata_audit("${OUTELF}")
endfunction()

#  ---- elf2image + image_info から DROM/IROM file_offs を実測 ----
function(elf2image ELF OUTBIN)
  run("elf2image ${OUTBIN}"
      LOGFILE "${STAGE}/${OUTBIN}.elf2image.log"
      CMD ${PY} -m esptool --chip ${A1_CHIP} elf2image
          --flash_mode dio --flash_freq ${A1_FLASH_FREQ} --flash_size ${A1_FLASH_SIZE}
          -o ${OUTBIN} ${ELF})
  if(NOT EXISTS "${STAGE}/${OUTBIN}")
    message(FATAL_ERROR "a1_xip_build: ${OUTBIN} が生成されなかった")
  endif()
endfunction()

#  image_info をパースして DROM_OFFS/IROM_OFFS を返す
function(image_offs BIN DROM_VAR IROM_VAR)
  run("image_info ${BIN}" OUTVAR _info CMD ${PY} -m esptool --chip ${A1_CHIP} image_info ${BIN})
  #  classic: grep '[DROM]' | grep -oE 'file_offs 0x…'
  set(_drom "")
  set(_irom "")
  string(REPLACE "\n" ";" _lines "${_info}")
  foreach(ln ${_lines})
    if(ln MATCHES "\\[DROM\\]")
      if(ln MATCHES "file_offs (0x[0-9a-fA-F]+)")
        set(_drom "${CMAKE_MATCH_1}")
      endif()
    elseif(ln MATCHES "\\[IROM\\]")
      if(ln MATCHES "file_offs (0x[0-9a-fA-F]+)")
        set(_irom "${CMAKE_MATCH_1}")
      endif()
    endif()
  endforeach()
  if(_drom STREQUAL "" OR _irom STREQUAL "")
    message(FATAL_ERROR "a1_xip_build: ${BIN} の image_info に DROM/IROM が無い\n${_info}")
  endif()
  set(${DROM_VAR} "${_drom}" PARENT_SCOPE)
  set(${IROM_VAR} "${_irom}" PARENT_SCOPE)
endfunction()

#  flash_cache_init.o を PADDR 定数付きでコンパイル（classic と同一フラグ・include無し）
function(compile_flashcache DROM_PADDR IROM_PADDR LOGNAME)
  run("compile flash_cache_init (${DROM_PADDR}/${IROM_PADDR})"
      LOGFILE "${STAGE}/${LOGNAME}"
      CMD ${GCC} -c -o objs/flash_cache_init.o -O2 -Wall -g -mlongcalls
          -DXIP_DROM_PADDR=${DROM_PADDR} -DXIP_IROM_PADDR=${IROM_PADDR}
          ${FLASHCACHE_SRC})
  if(NOT EXISTS "${OBJDIR}/flash_cache_init.o")
    message(FATAL_ERROR "a1_xip_build: flash_cache_init.o が生成されなかった")
  endif()
endfunction()

if(A1_TWO_PASS)
  #  ================= S3: 2パス PADDR 自己整合 =================
  #  ================= パス1: placeholder PADDR =================
  compile_flashcache("0x20000U" "0x30000U" "flashcache_compile1.log")
  link_xip("fmp_xip_pass1.elf")
  elf2image("fmp_xip_pass1.elf" "app_xip_pass1.bin")
  image_offs("app_xip_pass1.bin" DROM_OFFS1 IROM_OFFS1)

  #  PADDR = 0x10000 + file_offs + 8  (partition先頭 + セグfile_offs + セグヘッダ長)
  math(EXPR DROM_PADDR "0x10000 + ${DROM_OFFS1} + 8" OUTPUT_FORMAT HEXADECIMAL)
  math(EXPR IROM_PADDR "0x10000 + ${IROM_OFFS1} + 8" OUTPUT_FORMAT HEXADECIMAL)

  #  --- positive control: pass2 PADDR を意図的にずらす（レイアウト不変・内容だけ変わる） ---
  if(DEFINED A1_POISON_PADDR)
    math(EXPR DROM_PADDR "${DROM_PADDR} + ${A1_POISON_PADDR}" OUTPUT_FORMAT HEXADECIMAL)
    math(EXPR IROM_PADDR "${IROM_PADDR} + ${A1_POISON_PADDR}" OUTPUT_FORMAT HEXADECIMAL)
    message(STATUS "a1_xip_build: POISON 有効 pass2 PADDR += ${A1_POISON_PADDR}")
  endif()

  message(STATUS "a1_xip_build: pass1 DROM_OFFS=${DROM_OFFS1} IROM_OFFS=${IROM_OFFS1} -> DROM_PADDR=${DROM_PADDR} IROM_PADDR=${IROM_PADDR}")

  #  ================= パス2: 実測 PADDR =================
  #  classic は 0x%XU（大文字）で定数化。math の HEXADECIMAL は小文字なので合わせる。
  string(TOUPPER "${DROM_PADDR}" DROM_PADDR_U)
  string(TOUPPER "${IROM_PADDR}" IROM_PADDR_U)
  string(REPLACE "0X" "0x" DROM_PADDR_U "${DROM_PADDR_U}")
  string(REPLACE "0X" "0x" IROM_PADDR_U "${IROM_PADDR_U}")
  compile_flashcache("${DROM_PADDR_U}U" "${IROM_PADDR_U}U" "flashcache_compile2.log")
  link_xip("fmp_xip.elf")
  elf2image("fmp_xip.elf" "app_xip.bin")

  #  ================= [F] 自己整合チェック（classic は WARN 止まり→ここでは FATAL 化） =================
  image_offs("app_xip.bin" DROM_OFFS2 IROM_OFFS2)
  #  [F-1] レイアウト自己整合: pass1 と pass2 の file_offs が一致（従来チェック）。
  #  PADDR 定数を変えても Xtensa の大即値は literal pool 経由でコードサイズ不変＝
  #  レイアウト不動＝1回で収束、という不変条件が破れた瞬間を捕まえる。
  if(NOT DROM_OFFS2 STREQUAL DROM_OFFS1 OR NOT IROM_OFFS2 STREQUAL IROM_OFFS1)
    message(FATAL_ERROR "a1_xip_build: PADDR 自己整合失敗(レイアウト) pass1(${DROM_OFFS1}/${IROM_OFFS1}) != pass2(${DROM_OFFS2}/${IROM_OFFS2})")
  endif()
  #  [F-2] PADDR 値の直接照合: pass2 の実 file_offs から再計算した期待 PADDR が、
  #  flash_cache_init.o に実際に焼き込んだ PADDR（DROM_PADDR/IROM_PADDR）と一致するか。
  #  これが本来の「PADDR 自己整合」の直接検査である。[F-1] はレイアウト不変という
  #  必要条件しか見ないため、A1_POISON_PADDR（レイアウトを変えず PADDR 定数だけ
  #  ずらす positive control）では [F-1] は発火しない＝FATAL 経路の negative control に
  #  ならなかった（レビュー指摘・2026-07-20）。この [F-2] は poison 時に必ず発火するので、
  #  A1_POISON_PADDR が positive control（sha 変化）と negative control（[F-2] FATAL）を兼ねる。
  math(EXPR _drom_expect "0x10000 + ${DROM_OFFS2} + 8" OUTPUT_FORMAT HEXADECIMAL)
  math(EXPR _irom_expect "0x10000 + ${IROM_OFFS2} + 8" OUTPUT_FORMAT HEXADECIMAL)
  if(NOT DROM_PADDR STREQUAL _drom_expect OR NOT IROM_PADDR STREQUAL _irom_expect)
    message(FATAL_ERROR "a1_xip_build: PADDR 自己整合失敗(値) 焼込(${DROM_PADDR}/${IROM_PADDR}) != pass2実測から期待(${_drom_expect}/${_irom_expect})")
  endif()
else()
  #  ================= LX6: 単パス =================
  #  esp32_xip.ld が IROM/DROM を固定アドレスへ置く（S3 のような 64KB ページ MMU
  #  動的割当が無い）ので flash_cache_init.o も 2パス PADDR 決定も不要。
  #  classic `build_seam_s3_smp_esp32.sh` の link_xip → elf2image をそのまま写す。
  #  LX6 には PADDR が無いので positive control は A1_POISON_FREQ（elf2image の
  #  flash_freq を差し替え＝イメージヘッダのバイトが変わる）で行う（下段参照）。
  link_xip("fmp_xip.elf")
  elf2image("fmp_xip.elf" "app_xip.bin")
endif()

file(SHA256 "${STAGE}/app_xip.bin" _sha)
message(STATUS "a1_xip_build: OK app_xip.bin sha256=${_sha}")
