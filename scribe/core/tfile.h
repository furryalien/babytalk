// Transcript files: one plain-text file per local day, one line per speech stretch.
//
//   <dir>/2026-12-14.txt
//     # BabyTalk Scribe transcript, 2026-12-14, device "kitchen", local time UTC-0800
//     [09:41:07] put the kettle on would you
//     [09:41:15] i think it's already on
//
// The time is when the speech started (local time, from the platform's TZ). With no
// wall clock yet (an ESP32 before NTP), lines go to <dir>/undated.txt stamped with the
// time since listening began: "[+01:02:03] ...".
//
// Optional audio: <dir>/2026-12-14/094107.wav (16 kHz mono s16), same stamp as the line.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Wall-clock times before this (2025-01-01 UTC) count as "clock not set".
#define SCRIBE_EPOCH_MIN_MS 1735689600000LL

// "2026-12-14" for a wall-clock time (local), or "undated" if wall_ms is not set.
void tfile_day(int64_t wall_ms, char *out, size_t cap);

// "09:41:07" (local), or "+01:02:03" from up_ms when wall_ms is not set.
void tfile_stamp(int64_t wall_ms, int64_t up_ms, char *out, size_t cap);

// Append "[stamp] text\n" to the day's file (header first if the file is new). Returns 0
// on success, -1 if the file could not be written. `line_out` (optional) gets the line
// without its newline.
int tfile_append(const char *dir, const char *device, int64_t wall_ms, int64_t up_ms,
                 const char *text, char *line_out, size_t line_cap);

// Write PCM as a WAV beside the day's file (<dir>/<day>/<HHMMSS>.wav). 0 on success.
int tfile_wav(const char *dir, int64_t wall_ms, int64_t up_ms, const int16_t *pcm, int n);

// Write a 16 kHz mono s16 WAV file. 0 on success.
int wav_write(const char *path, const int16_t *pcm, int n, int rate);

// Make a directory (and its parents); existing is fine. 0 on success.
int tfile_mkdirs(const char *path);

// Collapse whitespace runs to one space, trim both ends, in place. Returns the length.
size_t tfile_tidy(char *s);

#ifdef __cplusplus
}
#endif
