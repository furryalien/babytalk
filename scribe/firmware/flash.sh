#!/usr/bin/env bash
# Build, then flash the firmware, a speech model and the word language model to a
# Waveshare ESP32-S3-CAM.
#   ./flash.sh [PORT] [MODEL]
#   ./flash.sh /dev/ttyACM0                               # default: the noisy int8 model
#   ./flash.sh /dev/ttyACM0 citrinet256_noisy_int4.mmrt   # any file in ../../models/
# Afterwards a model can also be changed from the SD card (scribe.cfg: model = ...).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
PORT="${1:-/dev/ttyACM0}"
MODEL="${2:-citrinet256_noisy_int8.mmrt}"
MODEL_PATH="$HERE/../../models/$MODEL"
LM_PATH="$HERE/../lm/english.slm"
[ -f "$MODEL_PATH" ] || { echo "no model $MODEL_PATH" >&2; exit 1; }
[ -f "$LM_PATH" ] || { echo "no language model $LM_PATH" >&2; exit 1; }
"$HERE/idf.sh" build
"$HERE/idf.sh" -p "$PORT" flash
export IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf-v5.5.1}"
. "$IDF_PATH/export.sh" >/dev/null 2>&1
python -m esptool --chip esp32s3 -p "$PORT" -b 921600 write_flash 0x310000 "$MODEL_PATH" 0xD10000 "$LM_PATH"
echo "Flashed. Watch it start with: $HERE/idf.sh -p $PORT monitor"
