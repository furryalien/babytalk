// Choosing the speech model without a computer: put a .mmrt on the SD card, name it in
// scribe.cfg (model = citrinet256_noisy_int8.mmrt) and reset. At boot, if the model
// partition doesn't already hold that file (by name and size, remembered in NVS), it is
// copied in, read back and compared, and remembered. ~10 s per MB on the S3-CAM's card.
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "app.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "mmrt.h"
#include "nvs.h"

static const char *TAG = "model";
#define CHUNK (64 * 1024)

static void remember(const char *name, uint32_t size)
{
    nvs_handle_t h;
    if (nvs_open("scribe", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "model", name);
    nvs_set_u32(h, "model_size", size);
    nvs_commit(h);
    nvs_close(h);
}

static bool installed(const char *name, uint32_t size)
{
    nvs_handle_t h;
    char have[96] = "";
    size_t n = sizeof(have);
    uint32_t sz = 0;
    if (nvs_open("scribe", NVS_READONLY, &h) != ESP_OK) return false;
    nvs_get_str(h, "model", have, &n);
    nvs_get_u32(h, "model_size", &sz);
    nvs_close(h);
    return !strcmp(have, name) && sz == size;
}

int model_install(void)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "model");
    if (!p) return -1;
    if (!g_cfg.model[0] || !sd_ok()) return 0;
    if (strchr(g_cfg.model, '/') || strstr(g_cfg.model, "..")) {
        ESP_LOGW(TAG, "model = %s: give a file name on the card, no folders", g_cfg.model);
        return -2;
    }
    char path[160];
    snprintf(path, sizeof(path), SD_MOUNT "/%s", g_cfg.model);
    struct stat sb;
    if (stat(path, &sb) != 0) {
        snprintf(path, sizeof(path), SD_MOUNT "/models/%s", g_cfg.model);
        if (stat(path, &sb) != 0) {
            ESP_LOGW(TAG, "model = %s: not on the card (looked in / and /models/)", g_cfg.model);
            return -2;
        }
    }
    uint32_t size = (uint32_t)sb.st_size;
    if (installed(g_cfg.model, size)) return 0;
    if (size > p->size || size < sizeof(mmrt_header_t)) {
        ESP_LOGE(TAG, "%s is %u bytes; the model partition holds %u", path, (unsigned)size, (unsigned)p->size);
        return -3;
    }
    FILE *f = fopen(path, "rb");
    uint8_t *a = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM), *b = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM);
    int rc = -4;
    if (!f || !a || !b) goto out;
    if (fread(a, 1, sizeof(mmrt_header_t), f) != sizeof(mmrt_header_t) || ((mmrt_header_t *)a)->magic != MMRT_MAGIC) {
        ESP_LOGE(TAG, "%s is not a .mmrt model", path);
        rc = -5;
        goto out;
    }
    ESP_LOGI(TAG, "installing %s (%.1f MB) into flash...", g_cfg.model, size / 1048576.0);
    remember("", 0);  // a half-written partition must not look installed
    uint32_t erase = (size + 4095) & ~4095u;
    if (esp_partition_erase_range(p, 0, erase) != ESP_OK) goto out;
    fseek(f, 0, SEEK_SET);
    for (uint32_t at = 0; at < size; at += CHUNK) {
        size_t n = size - at < CHUNK ? size - at : CHUNK;
        if (fread(a, 1, n, f) != n || esp_partition_write(p, at, a, n) != ESP_OK ||
            esp_partition_read(p, at, b, n) != ESP_OK || memcmp(a, b, n)) {
            ESP_LOGE(TAG, "copy failed at %u", (unsigned)at);
            goto out;
        }
        if ((at / CHUNK) % 16 == 0) ESP_LOGI(TAG, "  %u%%", (unsigned)((uint64_t)at * 100 / size));
    }
    remember(g_cfg.model, size);
    ESP_LOGI(TAG, "installed and verified");
    rc = 0;
out:
    if (f) fclose(f);
    heap_caps_free(a);
    heap_caps_free(b);
    return rc;
}
