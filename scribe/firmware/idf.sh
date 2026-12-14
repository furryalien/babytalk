#!/usr/bin/env bash
# idf.py wrapper: activates ESP-IDF v5.5.1, then passes all args through.
#   ./idf.sh build
#   ./idf.sh -p /dev/ttyACM0 flash monitor
# IDF_PATH defaults to ~/esp/esp-idf-v5.5.1.
set -e
export IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf-v5.5.1}"
. "$IDF_PATH/export.sh" >/dev/null 2>&1
cd "$(dirname "$0")"
exec idf.py "$@"
