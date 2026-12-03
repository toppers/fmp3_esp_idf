#  ESP32-P4 の I2C バスを**読み取りのみ**で実測する ESP-IDF アプリ（段T2・2026-08-15）
#  位置づけと安全の規律は ../README.md を読むこと。
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(i2c_scan)
