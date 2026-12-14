// The Waveshare S3-CAM's microSD slot: 1-bit SDMMC, CLK 16, CMD 43, D0 44 (as bench/main/bench_sd.c).
#include <stdio.h>

#include "app.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#define PIN_CLK 16
#define PIN_CMD 43
#define PIN_D0 44

static const char *TAG = "sd";
static sdmmc_card_t *s_card;

bool sd_mount(void)
{
    if (s_card) return true;
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = PIN_CLK;
    slot.cmd = PIN_CMD;
    slot.d0 = PIN_D0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    const esp_vfs_fat_sdmmc_mount_config_t mc = {
        .format_if_mount_failed = false,  // never wipe someone's card
        .max_files = 6,
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t e = esp_vfs_fat_sdmmc_mount(SD_MOUNT, &host, &slot, &mc, &s_card);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "no SD card (%s): insert a FAT32 card", esp_err_to_name(e));
        s_card = NULL;
        // a slow card can retry at the default speed
        if (e != ESP_ERR_TIMEOUT && e != ESP_FAIL) return false;
        host.max_freq_khz = SDMMC_FREQ_DEFAULT;
        if (esp_vfs_fat_sdmmc_mount(SD_MOUNT, &host, &slot, &mc, &s_card) != ESP_OK) {
            s_card = NULL;
            return false;
        }
    }
    ESP_LOGI(TAG, "SD card %s, %u MB", s_card->cid.name,
             (unsigned)((uint64_t)s_card->csd.capacity * s_card->csd.sector_size >> 20));
    return true;
}

bool sd_ok(void) { return s_card != NULL; }

void sd_usage(uint64_t *total, uint64_t *free_bytes)
{
    *total = *free_bytes = 0;
    if (s_card) esp_vfs_fat_info(SD_MOUNT, total, free_bytes);
}

int sd_save_cfg(void)
{
    if (!s_card) return -1;
    static char buf[3072];
    size_t n = cfg_format(&g_cfg, buf, sizeof(buf));
    FILE *f = fopen(CFG_PATH ".new", "w");
    if (!f) return -1;
    int rc = fwrite(buf, 1, n, f) == n ? 0 : -1;
    if (fclose(f)) rc = -1;
    if (rc) return rc;
    remove(CFG_PATH);
    return rename(CFG_PATH ".new", CFG_PATH) ? -1 : 0;
}
