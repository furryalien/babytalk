// Settings as "key = value" text (the ESP32's /sdcard/scribe.cfg; the host tool's
// --config). Unknown keys are ignored, '#' starts a comment.
#pragma once

#include <stddef.h>

#include "seg.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char device[32];      // name in file headers and on the network ("scribe")
    char wifi_ssid[33];
    char wifi_pass[65];
    char tz[64];          // POSIX TZ, e.g. "PST8PDT,M3.2.0,M11.1.0" ("UTC0")
    char ntp[64];         // NTP server ("pool.ntp.org")
    char api_token[65];   // the phone app's key for the board's HTTP API (made at first boot)
    char model[96];       // a .mmrt on the SD card to install into the model partition ("" = keep)
    int keep_audio;       // 1: a WAV per line beside the transcript (0)
    int lm;               // 1: decode with the word language model, if one is installed (1)
    int mic_gain;         // ES7210 PGA step 0..14, ~3 dB each (12)
    seg_params_t vad;     // onset_db, min_db, hang_ms, max_seconds below
} scribe_cfg_t;

void cfg_defaults(scribe_cfg_t *c);

// Apply "key = value" lines over what is already in c. Returns the number of keys used.
int cfg_parse(scribe_cfg_t *c, const char *text);

// One key; 0 if known and set, -1 if unknown or bad.
int cfg_set(scribe_cfg_t *c, const char *key, const char *value);

// The whole config as a commented scribe.cfg. Returns the length (truncated to cap).
size_t cfg_format(const scribe_cfg_t *c, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
