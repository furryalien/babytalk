# BabyTalk Scribe firmware: ambient speech to text into a transcript file per day on the SD
# card, for the Waveshare ESP32-S3-CAM. The engine is babytalk's components/ (stt_engine,
# mmrt, sram_pool); the pipeline is scribe/core, shared with the Android app and the host tool.
cmake_minimum_required(VERSION 3.16)
get_filename_component(BABYTALK "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(EXTRA_COMPONENT_DIRS "${BABYTALK}/components/stt_engine" "${BABYTALK}/components/mmrt"
                         "${BABYTALK}/components/sram_pool")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(babytalk_scribe)
