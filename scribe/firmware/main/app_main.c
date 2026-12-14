// BabyTalk Scribe for the Waveshare ESP32-S3-CAM: listens all the time, and writes what it
// hears to /sdcard/transcripts/<YYYY-MM-DD>.txt, one timestamped line per stretch of speech.
//
//   core 0: the mic task (ES7210, 16 kHz) feeding the VAD; Wi-Fi; the HTTP API
//   core 1: the worker, transcribing queued stretches (MMRT also borrows core 0 for each)
//
// Settings are /sdcard/scribe.cfg (made at first boot). The model is the one in the
// "model" partition; scribe.cfg's model = <file on the card> installs another. The word
// language model (english.slm) is read in place from the "lm" partition.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "app.h"
#include "ctcdec.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mic.h"
#include "nvs_flash.h"
#include "sram_pool.h"
#include "stt_engine.h"
#include "tfile.h"

static const char *TAG = "scribe";

scribe_cfg_t g_cfg;
scribe_t *g_scribe;
char g_model_desc[128] = "none";

#define MIC_CHUNK 1600  // 100 ms

// Beam search with the word language model in the "lm" partition, in place of greedy CTC.
static ctc_lm_t s_lm;
static ctc_beam_opts_t s_beam;

static int lm_decode(void *ctx, const int8_t *y, int frames, int stride, int vocab_n, int exp,
                     const char *const *vocab, char *text, size_t cap)
{
    (void)ctx;
    return ctc_beam(y, frames, stride, vocab_n, exp, vocab, &s_lm, &s_beam, text, cap);
}

// "" if the LM is on, else why not
static const char *lm_setup(void)
{
    if (!g_cfg.lm) return "lm = 0";
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x41, "lm");
    if (!p) return "no lm partition";
    const void *map;
    esp_partition_mmap_handle_t h;
    if (esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &map, &h)) return "lm mmap failed";
    if (ctc_lm_open(&s_lm, map, p->size)) {
        esp_partition_munmap(h);
        return "lm partition empty: flash english.slm";
    }
    ctc_beam_defaults(&s_beam);
    stt_engine_set_decoder(lm_decode, NULL);
    return "";
}

static void *psram_alloc(size_t n) { return heap_caps_aligned_alloc(16, n ? n : 1, MALLOC_CAP_SPIRAM); }
static void psram_free(void *p) { heap_caps_free(p); }

static int64_t wall_ms(void *ctx)
{
    (void)ctx;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static int transcribe(void *ctx, const int16_t *pcm, int n, char *text, size_t cap)
{
    (void)ctx;
    static stt_result_t r;  // 1 KB: off the worker's stack
    int rc = stt_engine_run(pcm, n, &r);
    snprintf(text, cap, "%s", rc == 0 ? r.text : "");
    return rc;
}

static void on_line(void *ctx, const char *line, int64_t wall)
{
    (void)ctx;
    (void)wall;
    live_add(line);
    printf("%s\n", line);
}

static void mic_task(void *arg)
{
    (void)arg;
    int16_t *buf = heap_caps_malloc(MIC_CHUNK * 2, MALLOC_CAP_INTERNAL);
    for (;;) {
        if (mic_read_mono(buf, MIC_CHUNK) == 0) {
            scribe_feed(g_scribe, buf, MIC_CHUNK);
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

static void worker_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!sd_ok()) {  // card pulled: let the queue hold the speech until it is back
            vTaskDelay(pdMS_TO_TICKS(5000));
            sd_mount();
            continue;
        }
        if (!scribe_step(g_scribe)) vTaskDelay(pdMS_TO_TICKS(50));
    }
}

static void load_cfg(void)
{
    cfg_defaults(&g_cfg);
    FILE *f = fopen(CFG_PATH, "r");
    bool save = false;
    if (f) {
        static char text[3072];
        size_t n = fread(text, 1, sizeof(text) - 1, f);
        text[n] = 0;
        fclose(f);
        cfg_parse(&g_cfg, text);
    } else {
        ESP_LOGI(TAG, "no %s: writing one with the defaults", CFG_PATH);
        save = true;
    }
    if (strlen(g_cfg.api_token) < 8) {  // the phone app's key, and the access point's password
        uint8_t b[8];
        esp_fill_random(b, sizeof(b));
        for (int i = 0; i < 8; i++) snprintf(g_cfg.api_token + 2 * i, 3, "%02x", b[i]);
        save = true;
    }
    if (save && sd_save_cfg()) ESP_LOGE(TAG, "could not write %s", CFG_PATH);
}

void app_main(void)
{
    sram_pool_reserve();  // first, before internal RAM fragments
    if (nvs_flash_init() != ESP_OK) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    live_init();
    printf("\nBabyTalk Scribe " SCRIBE_VERSION "\n");

    while (!sd_mount()) {
        ESP_LOGW(TAG, "waiting for a FAT32 microSD card (transcripts and settings live there)");
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
    load_cfg();
    net_apply_tz();
    ESP_LOGI(TAG, "device \"%s\", api_token %s (also in scribe.cfg)", g_cfg.device, g_cfg.api_token);

    int mi = model_install();
    if (mi) ESP_LOGW(TAG, "model install: %d (keeping the model in flash)", mi);
    int rc = stt_engine_open();
    if (rc) {
        ESP_LOGE(TAG, "no speech model in flash (%d): flash one to the model partition (0x310000)", rc);
    } else {
        stt_engine_cache(3 * 1024 * 1024);  // 3 MB of weights in PSRAM: ~60 ms faster per stretch
        stt_info_t info;
        stt_engine_info(&info);
        snprintf(g_model_desc, sizeof(g_model_desc), "%s%s%s, %.1f MB", g_cfg.model[0] ? g_cfg.model : "",
                 g_cfg.model[0] ? ", " : "", info.int4_ops ? "int4" : "int8", info.model_bytes / 1048576.0);
        const char *why = lm_setup();
        size_t dl = strlen(g_model_desc);
        if (!why[0])
            snprintf(g_model_desc + dl, sizeof(g_model_desc) - dl, ", dictionary of %u words", (unsigned)s_lm.n_words);
        else
            ESP_LOGW(TAG, "no language model (%s): greedy decoding", why);
        ESP_LOGI(TAG, "model %s; internal free %u, PSRAM free %u", g_model_desc, (unsigned)info.internal_free,
                 (unsigned)info.psram_free);
    }

    net_start();
    web_start();
    if (rc) return;  // the API stays up, so the status says what is wrong

    scribe_opts_t o = {0};
    o.transcribe = transcribe;
    o.now_ms = wall_ms;
    o.on_line = on_line;
    o.alloc = psram_alloc;
    o.release = psram_free;
    o.dir = TRANSCRIPT_DIR;
    o.device = g_cfg.device;
    o.keep_audio = g_cfg.keep_audio;
    o.vad = &g_cfg.vad;
    g_scribe = scribe_new(&o);
    if (!g_scribe) {
        ESP_LOGE(TAG, "out of PSRAM");
        return;
    }
    if ((rc = mic_open(g_cfg.mic_gain)) || mic_start()) {
        ESP_LOGE(TAG, "microphone (ES7210) failed: %d", rc);
        return;
    }
    xTaskCreatePinnedToCore(mic_task, "mic", 4096, NULL, configMAX_PRIORITIES - 2, NULL, 0);
    xTaskCreatePinnedToCore(worker_task, "scribe", 8192, NULL, 2, NULL, 1);
    ESP_LOGI(TAG, "listening; transcripts in " TRANSCRIPT_DIR "/");

    for (;;) {  // a status line a minute on the console
        vTaskDelay(pdMS_TO_TICKS(60000));
        scribe_stats_t st;
        scribe_stats(g_scribe, &st);
        char day[16];
        tfile_day(wall_ms(NULL), day, sizeof(day));
        ESP_LOGI(TAG, "%s | room %.0f dB | %u lines, %u empty, %u skipped, %u queued | last took %.0f ms for %.1f s | %s %s",
                 day, st.floor_db, (unsigned)st.lines, (unsigned)st.empty, (unsigned)st.skipped, (unsigned)st.queued,
                 st.last_ms, st.last_audio_ms / 1000.0f, net_mode(), net_ip());
    }
}
