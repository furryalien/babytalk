# libscribe.so: scribe/core (the same pipeline as the board) + the speech engine on MMRT's
# portable kernels, behind a small JNI layer.
cmake_minimum_required(VERSION 3.22)
project(scribe C)

get_filename_component(BT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CORE "${BT}/scribe/core")

add_library(scribe SHARED
    src/main/jni/scribe_jni.c
    ${CORE}/seg.c ${CORE}/tfile.c ${CORE}/cfg.c ${CORE}/scribe.c ${CORE}/stt_port.c ${CORE}/ctcdec.c
    ${BT}/stt/main/stt_core.c
    ${BT}/mmrt/mmrt.c ${BT}/mmrt/mmrt_ref.c ${BT}/mmrt/mmrt_port.c)
target_include_directories(scribe PRIVATE ${CORE} ${BT}/mmrt ${BT}/stt/main)
set_target_properties(scribe PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
target_compile_options(scribe PRIVATE -O3 -Wall -Wno-unused-parameter -Wno-sign-compare)
target_link_libraries(scribe log m)
# 16 KB pages (Android 15+ devices)
target_link_options(scribe PRIVATE "-Wl,-z,max-page-size=16384")
