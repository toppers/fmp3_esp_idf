#
#  C++ ランタイム smoke テスト（m5/compat/1-3 検証）：自己完結ビルド。
#
#  run_tests_cmake.sh（51件 C 機能テスト）とは独立。SRAM plain ELF（fmp）を
#    作り，QEMU(esp32s3, PRC2) で走らせる。fmp3/test_cmake/CMakeLists.txt を土台に
#    C++（-fno-exceptions -fno-rtti -fno-threadsafe-statics）と libstdc++/libsupc++
#    を足したもの。実 cxx_runtime.cpp（operator new/delete, esp_run_init_array）を
#    そのままリンクし，esp_shim_malloc/free は shim_arena.c で差し替える。
#
#  使い方: m5/compat/test/run.sh
#
cmake_minimum_required(VERSION 3.23)

get_filename_component(R "${CMAKE_CURRENT_SOURCE_DIR}/../../.." REALPATH)
set(TESTDIR ${CMAKE_CURRENT_SOURCE_DIR})

set(FMP3_COMPILE_DEFS TOPPERS_QEMU)
set(FMP3_INCLUDE_DIRS ${R}/fmp3/test_ovr ${R}/fmp3/fmp3_core/test ${TESTDIR})

project(cxx_smoke C CXX ASM)

set(FMP3_TARGET       esp32s3_devkitc_gcc)
set(FMP3_TARGET_DIR   ${R}/fmp3/target/esp32s3_devkitc_gcc)
set(FMP3_LIBRARY_ONLY ON)
set(FMP3_PRC_NUM      2)

set(FMP3_APPLDIR  ${TESTDIR})
set(FMP3_APPLNAME cxx_smoke)

add_subdirectory(${R}/fmp3/fmp3_core ${CMAKE_BINARY_DIR}/fmp3_core_build)

set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)

#  共通 include / 定義（test_cmake と同じ）
add_library(test_common INTERFACE)
target_compile_definitions(test_common INTERFACE
    TOPPERS_QEMU TOPPERS_OMIT_TECS OMIT_DATA_INIT TNUM_PRCID=2)
target_include_directories(test_common INTERFACE
    ${R}/fmp3/fmp3_core/include
    ${R}/fmp3/target/esp32s3_devkitc_gcc
    ${R}/fmp3/arch/xtensa_gcc/esp32s3
    ${R}/fmp3/arch/xtensa_gcc/common
    ${R}/fmp3/fmp3_core/arch/gcc
    ${R}/fmp3/fmp3_core
    ${R}/fmp3/test_ovr
    ${R}/fmp3/fmp3_core/test
    ${R}/esp/shim              # esp_shim.h / esp_shim_public.h
    ${R}/m5/compat         # cxx_runtime.h
    ${GEN_DIR}
    ${R}/fmp3/fmp3_core/tecs_kernel)

#  C オブジェクト（app + syssvc + library + chip_serial + arena/stub）
add_library(test_objs OBJECT
    ${TESTDIR}/cxx_smoke.c
    ${TESTDIR}/shim_arena.c
    ${R}/fmp3/fmp3_core/syssvc/syslog.c
    ${R}/fmp3/fmp3_core/syssvc/banner.c
    ${R}/fmp3/fmp3_core/syssvc/test_svc.c
    ${R}/fmp3/arch/xtensa_gcc/esp32s3/chip_serial.c
    ${R}/fmp3/fmp3_core/library/log_output.c
    ${R}/fmp3/fmp3_core/library/vasyslog.c
    ${R}/fmp3/fmp3_core/library/t_perror.c
    ${R}/fmp3/fmp3_core/library/strerror.c
    ${R}/fmp3/test_ovr/sio_cbr_stub.c
    ${R}/fmp3/test_ovr/rand_stub.c)
target_compile_options(test_objs PRIVATE -O2 -Wall -g -mlongcalls)
target_link_libraries(test_objs PRIVATE test_common)
add_dependencies(test_objs generate_cfg_gen_files)

#  C++ オブジェクト（実 cxx_runtime.cpp + テスト C++）。段階1のコンパイルフラグ。
add_library(test_cxx OBJECT
    ${R}/m5/compat/cxx_runtime.cpp
    ${TESTDIR}/cxx_smoke_cpp.cpp)
target_compile_options(test_cxx PRIVATE
    -O2 -Wall -g -mlongcalls
    -fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17)
target_link_libraries(test_cxx PRIVATE test_common)
add_dependencies(test_cxx generate_cfg_gen_files)

#  start.S（ALLFUNC + -I kernel）
add_library(test_start OBJECT
    ${R}/fmp3/arch/xtensa_gcc/common/start.S)
target_compile_options(test_start PRIVATE -O2 -g -mlongcalls)
target_link_libraries(test_start PRIVATE test_common)
target_compile_definitions(test_start PRIVATE ALLFUNC)
target_include_directories(test_start PRIVATE ${R}/fmp3/fmp3_core/kernel)
add_dependencies(test_start generate_cfg_gen_files)

#  plain fmp ELF（SRAM リンク）。C++ を含むので CXX ドライバでリンク
#  （libstdc++/libsupc++ の探索路が入る）。
set(LDSCRIPT ${R}/fmp3/target/esp32s3_devkitc_gcc/esp32s3_devkitc.ld)

add_executable(fmp
    $<TARGET_OBJECTS:test_start>
    $<TARGET_OBJECTS:test_objs>
    $<TARGET_OBJECTS:test_cxx>)
set_target_properties(fmp PROPERTIES LINKER_LANGUAGE CXX)
#  libstdc++/libsupc++ はリンクしない：shared_ptr/atomic はヘッダのみで完結し
#   （make_shared 回避で _S_eq も不要），必要な外部シンボルは operator new/delete
#    （cxx_runtime.cpp が供給）のみ。libstdc++ を足すと EH globals→pthread や
#    newlib syscall スタブを芋づるで要求してしまうため入れない。
target_link_libraries(fmp PRIVATE fmp3 c gcc)
target_link_options(fmp PRIVATE -nostdlib -mlongcalls -Wl,-T,${LDSCRIPT})
set_property(TARGET fmp APPEND PROPERTY LINK_DEPENDS ${LDSCRIPT})
