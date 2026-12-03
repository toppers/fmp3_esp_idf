#!/bin/bash
#
#  C++ ランタイム smoke テスト（m5/compat/1-3）を CMake でビルドし QEMU で走らせる。
#  実機不要。run_tests_cmake.sh（51件）とは独立。
#
set -u
REPO="$(cd "$(dirname "$0")/../../.." && pwd -P)"
TESTDIR="$REPO/m5/compat/test"
BUILD="$REPO/build/cxx_smoke"
CAPTURE_SEC="${CAPTURE_SEC:-20}"

TC="$(ls -d "$HOME"/tools/espressif/tools/xtensa-esp-elf/esp-14.2.0_*/xtensa-esp-elf/bin 2>/dev/null | sort | tail -1)"
[ -n "$TC" ] || { echo "toolchain not found"; exit 1; }
export PATH="$HOME/.mcuxpressotools/cmake-3.30.0-linux-x86_64/bin:$HOME/.mcuxpressotools/ninja-1.12.1:$TC:$PATH"
: "${SOURCE_DATE_EPOCH:=1500000000}"; export SOURCE_DATE_EPOCH

echo "==== [0] freertos 互換ヘッダ コンパイルチェック（-fsyntax-only） ===="
cat > /tmp/m5_compat_hdr_check.cpp <<'EOF'
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/portmacro.h"
#include "cxx_runtime.h"
/* 実際に写像が型整合することを軽く行使（リンクはしない） */
static void use(void) {
    vTaskDelay(1);
    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    taskENTER_CRITICAL(&mux); taskEXIT_CRITICAL(&mux);
    SemaphoreHandle_t s = xSemaphoreCreateBinary();
    (void) xSemaphoreGive(s); (void) xSemaphoreTake(s, portMAX_DELAY);
    QueueHandle_t q = xQueueCreate(4, 4);
    (void) q; (void) xTaskGetTickCount(); (void) xPortGetCoreID();
    esp_run_init_array();
}
extern "C" void m5_compat_hdr_check(void) { use(); }
EOF
"$TC/xtensa-esp32s3-elf-g++" -fsyntax-only -mlongcalls \
    -fno-exceptions -fno-rtti -fno-threadsafe-statics -std=gnu++17 \
    -DTOPPERS_QEMU -DTNUM_PRCID=2 \
    -I"$REPO/m5/compat/freertos" -I"$REPO/m5/compat" -I"$REPO/esp/shim" \
    -I"$REPO/fmp3/fmp3_core/include" -I"$REPO/fmp3/target/esp32s3_devkitc_gcc" \
    -I"$REPO/fmp3/arch/xtensa_gcc/esp32s3" -I"$REPO/fmp3/arch/xtensa_gcc/common" \
    -I"$REPO/fmp3/fmp3_core/arch/gcc" -I"$REPO/fmp3/fmp3_core" \
    /tmp/m5_compat_hdr_check.cpp \
    && echo "HDRCHECK: OK" || { echo "HDRCHECK: FAIL"; exit 1; }

echo "==== [1] configure + build ===="
rm -rf "$BUILD"
cmake -S "$TESTDIR" -B "$BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/toolchain-xtensa-esp32s3.cmake" \
    > "$BUILD.cfg.log" 2>&1 || { echo "CONFIGURE FAIL"; tail -30 "$BUILD.cfg.log"; exit 1; }
cmake --build "$BUILD" > "$BUILD.bld.log" 2>&1 || { echo "BUILD FAIL"; tail -40 "$BUILD.bld.log"; exit 1; }
[ -x "$BUILD/fmp" ] || { echo "NO ELF"; exit 1; }
echo "BUILD: OK  ($BUILD/fmp)"

echo "==== [2] atomics 逆アセンブル確認（s32c1i インライン, __atomic 未参照） ===="
"$TC/xtensa-esp32s3-elf-nm" "$BUILD/fmp" | grep -iE "__atomic_(fetch|load|store|compare)" \
    && echo "ATOMIC-LINK: FAIL (__atomic 参照あり=libatomic必要)" \
    || echo "ATOMIC-LINK: OK (no __atomic_* symbol; inlined s32c1i)"

echo "==== [3] QEMU 実行（PRC2, ${CAPTURE_SEC}s） ===="
"$REPO/scripts/run_qemu.sh" "$BUILD/fmp" "$CAPTURE_SEC" 2>&1 | tee "$BUILD.qemu.txt"
echo "==== 判定 ===="
grep -oE "TTSP_RESULT: [A-Z]+" "$BUILD.qemu.txt" | head -1
