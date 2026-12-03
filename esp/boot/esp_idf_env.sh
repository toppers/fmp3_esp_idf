# ESP-IDF submodule への単一インタフェース。
# 各 build スクリプトから `source "$(dirname "$0")/esp_idf_env.sh"` で読む。
# REPO は呼び出し側で定義済み前提（既存 build スクリプトの慣習）。env で上書き可。
: "${REPO:?REPO must be set before sourcing esp_idf_env.sh}"
ESPIDF="${ESPIDF:-$REPO/esp-idf}"
export ESPIDF
