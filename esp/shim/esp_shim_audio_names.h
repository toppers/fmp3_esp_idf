/*
 *  TOPPERS/FMP3 ESP32-S3/LX6 移植 — 音声 worker タスク名の**単一真実源**
 *
 *  ------------------------------------------------------------------------
 *  なぜ要るか（C-2-1・2026-08-03・T-5）
 *  ------------------------------------------------------------------------
 *  合成構成（`M5_USE_ESP_SHIM`）では `esp_shim_task_create()` が
 *  **タスク名の `strcmp`** で「音声 worker か blob か」を振り分け、音声だけを
 *  `TA_FPU` の専用プールへ落とす（`esp/shim/esp_shim.c`・`esp_shim.cfg` の
 *  `SHIM_AUDIO_TSK1/2`）。名前が一致しなければ **blob プール**へ落ちるが、
 *  blob プールの属性は S3 では `SHIM_TA_FPU == TA_NULL`＝**FPU 無し**である。
 *  音声は浮動小数点を使うので、そのまま走らせると
 *  `Coprocessor0Disabled`（EXCCAUSE=32）になるか、`notify` を持たない
 *  スロットに入って**通知が永久に来ない**。
 *
 *  問題は、この振り分けが **名前のずれに対して fail-open** だったこと：
 *    M5Unified 側（`m5/M5Unified/src/utility/{Speaker,Mic}_Class.cpp` の
 *    `xTaskCreate(..., "spk_task"/"mic_task", ...)`）の綴りとの突合が
 *    **ビルド時にも実行時にも 1 件も無かった**。
 *    ⇒ submodule を bump して上流が名前を変えた瞬間、音声 worker は
 *      **黙って**blob プールへ戻る（ログも出ない）。
 *
 *  ------------------------------------------------------------------------
 *  どう塞いだか
 *  ------------------------------------------------------------------------
 *  1. 名前をここ（1 箇所）に置き、`esp_shim.c` はここだけを読む。
 *  2. **ビルド時**に、この定義と `m5/M5Unified` の実ソースを突き合わせる
 *     （repo-root `CMakeLists.txt` の `a1_check_audio_task_names`。
 *      `CMAKE_CONFIGURE_DEPENDS` に両 .cpp を登録してあるので、
 *      **submodule を bump すると configure がやり直され検査が再実行される**）。
 *     突合できなければ **FATAL**（＝「検査が走らなかった」を合格にしない）。
 *  3. `m5/M5Unified` submodule は**無改変**という不変条件は守る（吸収はシム側）。
 */
#ifndef ESP_SHIM_AUDIO_NAMES_H
#define ESP_SHIM_AUDIO_NAMES_H

/*  M5Unified の xTaskCreate に渡される名前と**バイト単位で**一致させること。
 *  この 2 行の綴りは CMake が正規表現で読む（下の形を崩さないこと）。 */
#define ESP_SHIM_AUDIO_TASK_NAME_SPK	"spk_task"
#define ESP_SHIM_AUDIO_TASK_NAME_MIC	"mic_task"

#endif /* ESP_SHIM_AUDIO_NAMES_H */
