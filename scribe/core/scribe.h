// BabyTalk Scribe: always-on listening -> speech stretches -> text -> a transcript file
// per day. Platform-free C, compiled unchanged into the ESP32 firmware, the Android app
// and the host tool (the way pocket-tank compiles one common/ into every build).
//
// Two threads drive it:
//   the audio thread calls scribe_feed() with 16 kHz mono PCM as it arrives: cheap (the
//     VAD), never blocks; finished stretches go on a queue.
//   a worker thread calls scribe_step(): transcribes the oldest queued stretch (seconds of
//     CPU) and appends its line to the day's file.
// The queue and the audio ring are single-producer single-consumer: no locks.
// If the worker falls more than the ring (65 s) behind, the audio is gone: the stretch
// is skipped and the transcript says so.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "seg.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCRIBE_VERSION "0.1.0"
#define SCRIBE_RATE 16000
#define SCRIBE_RING_SAMPLES (1u << 20)  // 65.5 s of audio (2 MB)
#define SCRIBE_QUEUE 32
#define SCRIBE_LINE_MAX 1100

typedef struct {
    // Text for n samples of 16 kHz mono PCM into text (NUL-terminated). 0 on success.
    int (*transcribe)(void *ctx, const int16_t *pcm, int n, char *text, size_t cap);
    // Wall clock, ms since 1970 (UTC); anything before 2025 means "not set yet".
    int64_t (*now_ms)(void *ctx);
    // Optional: every line written, e.g. for a live view ("[09:41:07] hello").
    void (*on_line)(void *ctx, const char *line, int64_t wall_ms);
    // Optional allocator for the ring and buffers (the ESP32 puts them in PSRAM).
    void *(*alloc)(size_t bytes);
    void (*release)(void *p);
    void *ctx;
    const char *dir;     // where the day files go (made if missing)
    const char *device;  // name in file headers
    int keep_audio;      // also write each stretch as a WAV
    const seg_params_t *vad;  // NULL: seg_defaults()
} scribe_opts_t;

typedef struct {
    uint32_t stretches;   // speech stretches found
    uint32_t lines;       // lines written
    uint32_t empty;       // stretches the model heard no words in
    uint32_t skipped;     // stretches lost because the worker was too far behind
    uint32_t write_errors;
    uint32_t queued;      // waiting for the worker now
    float level_db, floor_db;  // last block and the room's noise floor (dBFS)
    int in_speech;
    float last_ms;        // time spent transcribing the last stretch
    float last_audio_ms;  // its length
    char last_line[SCRIBE_LINE_MAX + 16];
} scribe_stats_t;

typedef struct scribe scribe_t;

scribe_t *scribe_new(const scribe_opts_t *opts);
void scribe_free(scribe_t *s);

// Audio thread: any number of samples.
void scribe_feed(scribe_t *s, const int16_t *pcm, int n);

// Worker thread: handle one queued stretch. 1 if one was handled, 0 if the queue was empty.
int scribe_step(scribe_t *s);

// Audio thread: end the current stretch now (stop listening, end of a file).
void scribe_flush(scribe_t *s);

// Any thread (approximate while running).
void scribe_stats(scribe_t *s, scribe_stats_t *st);

// Change keep_audio while running.
void scribe_set_keep_audio(scribe_t *s, int on);

#ifdef __cplusplus
}
#endif
