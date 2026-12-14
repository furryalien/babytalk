// Shared state of the Scribe firmware.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cfg.h"
#include "scribe.h"

#define SD_MOUNT "/sdcard"
#define TRANSCRIPT_DIR SD_MOUNT "/transcripts"
#define CFG_PATH SD_MOUNT "/scribe.cfg"

extern scribe_cfg_t g_cfg;
extern scribe_t *g_scribe;
extern char g_model_desc[128];  // "citrinet256_noisy_int8.mmrt, int8, 9.3 MB, dictionary of 50000 words"

// sdcard.c
bool sd_mount(void);           // 1-bit SDMMC; true when mounted
bool sd_ok(void);
void sd_usage(uint64_t *total, uint64_t *free_bytes);
int sd_save_cfg(void);         // write g_cfg to scribe.cfg (0 on success)

// net.c
void net_start(void);          // Wi-Fi (station, or its own access point), NTP, mDNS
bool net_clock_ok(void);       // the wall clock is set (NTP or the phone)
const char *net_ip(void);      // "192.168.1.23", "" when offline
const char *net_mode(void);    // "station", "access point", "off"
void net_apply_tz(void);

// web.c
void web_start(void);

// model_install.c: install g_cfg.model from the SD card into the model partition if it
// isn't the one there. Returns 0 (nothing to do or installed), negative on failure.
int model_install(void);

// live.c: the last lines written, for the app's live view
void live_init(void);
void live_add(const char *line);
// JSON array of lines with seq > after into out; returns the newest seq.
uint32_t live_json(uint32_t after, char *out, size_t cap);

// JSON string escaping into out (no quotes). Returns the length.
size_t json_esc(const char *s, char *out, size_t cap);
