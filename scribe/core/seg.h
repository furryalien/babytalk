// Speech segmenter for ambient listening: an energy VAD over 20 ms blocks with a
// noise floor that follows the room (the wake-mode logic of stt/main/main.cpp, made a
// pure state machine so it can be tested on the host and shared by every platform).
//
// Feed it one dB value per 20 ms block with the absolute sample position just after the
// block; it reports finished speech stretches as [start, end) sample positions. Positions
// are uint32 sample counters at 16 kHz and may wrap (every ~74 h): only differences are
// used. A stretch longer than max_samples is cut at the quietest block of the last
// cut_window and the rest carries on as the next stretch, so nothing is transcribed twice.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SEG_BLOCK 320  // 20 ms at 16 kHz
#define SEG_HIST 256   // blocks of dB history kept for choosing a cut (5 s)
#define SEG_SMOOTH 5   // blocks averaged into the level the decisions use (100 ms)
#define SEG_WINDOW 200 // blocks searched for the room's quietest moment (4 s)

typedef struct {
    float onset_db;         // a block this far above the floor is loud (10)
    float hold_db;          // speech continues while the last 100 ms stay this far above the floor (8)
    float drop_db;          // or while they stay within this of the speech's own level (22)
    float min_db;           // and loud also means above this absolute level, dBFS (-55)
    int onset_blocks;       // loud blocks in a row that start speech (2)
    int hang_blocks;        // quiet blocks in a row that end it (30: 600 ms)
    int calib_blocks;       // blocks that set the first floor (25: 0.5 s)
    int pre_samples;        // audio kept before the onset (300 ms)
    int max_samples;        // longest stretch before a cut (15 s)
    int min_voiced_blocks;  // shorter stretches are clicks, dropped (8: 160 ms)
    int cut_window_blocks;  // where to look for a cut (100: the last 2 s)
} seg_params_t;

typedef struct {
    seg_params_t p;
    float floor_db, level_db, peak_db, track_db;
    uint32_t blocks;  // blocks seen (saturates)
    int in_speech, loud, quiet, voiced;
    uint32_t start;   // current stretch start (sample position)
    float hist[SEG_HIST];    // dB per block
    float smooth[SEG_HIST];  // 100 ms means
} seg_t;

void seg_defaults(seg_params_t *p);
void seg_init(seg_t *s, const seg_params_t *p);

// dB of one block of PCM (dBFS, ~-90 for digital silence, 0 for full scale).
float seg_block_db(const int16_t *pcm, int n);

// One 20 ms block: its level and the sample position just past it. Returns 1 and sets
// *start / *end when a stretch is finished.
int seg_push(seg_t *s, float db, uint32_t pos_end, uint32_t *start, uint32_t *end);

#ifdef __cplusplus
}
#endif
