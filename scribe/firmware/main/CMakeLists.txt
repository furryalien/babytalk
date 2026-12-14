get_filename_component(R "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CORE "${R}/scribe/core")
idf_component_register(
    SRCS "app_main.c" "sdcard.c" "net.c" "web.c" "model_install.c" "live.c"
         "${R}/stt/main/mic.c"
         "${CORE}/seg.c" "${CORE}/tfile.c" "${CORE}/cfg.c" "${CORE}/scribe.c" "${CORE}/ctcdec.c"
    INCLUDE_DIRS "." "${CORE}" "${R}/stt/main"
    REQUIRES stt_engine mmrt sram_pool esp_driver_i2c esp_driver_i2s esp_driver_sdmmc sdmmc fatfs
             esp_wifi esp_netif esp_event nvs_flash esp_http_server esp_partition spi_flash
             esp_timer lwip
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-format-truncation)
# the version, for the API and the Android app: scribe/core/scribe.h's SCRIBE_VERSION
