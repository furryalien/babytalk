#include "seg.h"

#include <math.h>
#include <string.h>

void seg_defaults(seg_params_t *p)
{
    p->onset_db = 10.0f;
    p->hold_db = 8.0f;
    p->drop_db = 22.0f;
    p->min_db = -55.0f;
    p->onset_blocks = 2;
    p->hang_blocks = 30;
    p->calib_blocks = 25;
    p->pre_samples = 300 * 16;
    p->max_samples = 15 * 16000;
    p->min_voiced_blocks = 8;
    p->cut_window_blocks = 100;
}

void seg_init(seg_t *s, const seg_params_t *p)
{
    memset(s, 0, sizeof(*s));
    if (p) {
        s->p = *p;
    } else {
        seg_defaults(&s->p);
    }
    if (s->p.cut_window_blocks > SEG_HIST - 1) s->p.cut_window_blocks = SEG_HIST - 1;
    if (s->p.cut_window_blocks < 1) s->p.cut_window_blocks = 1;
    if (s->p.hang_blocks < 1) s->p.hang_blocks = 1;
    s->floor_db = s->track_db = -90.0f;
    s->level_db = -90.0f;
}

float seg_block_db(const int16_t *pcm, int n)
{
    double sq = 0;
    for (int i = 0; i < n; i++) sq += (double)pcm[i] * pcm[i];
    return 10.0f * log10f((float)(sq / (n > 0 ? n : 1)) + 1.0f) - 90.3f;
}

int seg_push(seg_t *s, float db, uint32_t pos_end, uint32_t *start, uint32_t *end)
{
    const seg_params_t *p = &s->p;
    s->level_db = db;
    s->hist[s->blocks % SEG_HIST] = db;
    uint32_t seen = s->blocks;  // blocks before this one
    if (s->blocks < 0xFFFFFFF0u) s->blocks++;

    // 100 ms means of the level (a room's noise flickers a few dB block to block)
    float mean = 0;
    uint32_t nm = seen + 1 < SEG_SMOOTH ? seen + 1 : SEG_SMOOTH;
    for (uint32_t k = 0; k < nm; k++) mean += s->hist[(seen - k) % SEG_HIST];
    mean /= (float)nm;
    s->smooth[seen % SEG_HIST] = mean;

    // The noise floor, two ways:
    //  - a tracker: the mean of the first calib_blocks, then falling fast toward quieter
    //    blocks and creeping up (~2.5 dB/s between stretches of speech, ~1 dB/s during them)
    //  - minimum statistics: the quietest 100 ms of the last 4 s, so the floor catches up at
    //    once when the room gets noisier (a TV comes on; or the very start was dead silent).
    //    During speech it is held at least drop_db under the speech, so a long run of words
    //    can't pass itself off as the room.
    if (seen < (uint32_t)p->calib_blocks) {
        s->track_db = seen ? s->track_db + (db - s->track_db) / (float)(seen + 1) : db;
        s->floor_db = s->track_db;
        return 0;
    }
    s->track_db = db < s->track_db ? s->track_db + 0.3f * (db - s->track_db)
                                   : s->track_db + (s->in_speech ? 0.02f : 0.05f);
    float wmin = 1e9f;
    uint32_t nw = seen + 1 < SEG_WINDOW ? seen + 1 : SEG_WINDOW;
    for (uint32_t k = 0; k < nw; k++) {
        float v = s->smooth[(seen - k) % SEG_HIST];
        if (v < wmin) wmin = v;
    }
    if (s->in_speech && wmin > s->peak_db - p->drop_db) wmin = s->peak_db - p->drop_db;
    s->floor_db = wmin > s->track_db ? wmin : s->track_db;

    const int is_loud = db > s->floor_db + p->onset_db && db > p->min_db;
    if (!s->in_speech) {
        s->loud = is_loud ? s->loud + 1 : 0;
        if (s->loud >= p->onset_blocks) {
            s->in_speech = 1;
            s->quiet = 0;
            s->voiced = s->loud;
            s->peak_db = db;
            uint32_t back = (uint32_t)(s->loud * SEG_BLOCK + p->pre_samples);
            uint32_t avail = s->blocks * (uint32_t)SEG_BLOCK;  // samples seen (no wrap yet)
            if (s->blocks < 0xFFFFFFF0u / SEG_BLOCK && back > avail) back = avail;
            s->start = pos_end - back;
        }
        return 0;
    }

    if (is_loud) s->voiced++;
    // the speech's own level: its loudest, falling 2.5 dB/s so it tracks the current talker
    s->peak_db = db > s->peak_db ? db : s->peak_db - 0.05f;
    // quiet: the last 100 ms is near the floor, or far below the speech
    const int quiet = mean < s->floor_db + p->hold_db || mean < s->peak_db - p->drop_db;
    s->quiet = quiet ? s->quiet + 1 : 0;
    const uint32_t len = pos_end - s->start;

    if (s->quiet >= p->hang_blocks) {  // the stretch ended: keep ~100 ms of its tail
        s->in_speech = 0;
        s->loud = 0;
        int keep = 5 < p->hang_blocks ? 5 : p->hang_blocks;
        uint32_t e = pos_end - (uint32_t)((p->hang_blocks - keep) * SEG_BLOCK);
        if (s->voiced < p->min_voiced_blocks || e - s->start < (uint32_t)SEG_BLOCK) return 0;
        *start = s->start;
        *end = e;
        return 1;
    }
    if (len < (uint32_t)p->max_samples) return 0;

    // Still talking at the cap: cut at the quietest block of the last cut_window, never
    // the very last block (it would leave an empty next stretch).
    int w = p->cut_window_blocks;
    if ((uint32_t)w >= len / SEG_BLOCK) w = (int)(len / SEG_BLOCK) - 1;
    int best_k = 1;
    float best = 1e9f;
    for (int k = 1; k <= w; k++) {  // k blocks back from this one
        float v = s->hist[(seen - (uint32_t)k + SEG_HIST * 4u) % SEG_HIST];
        if (v < best) {
            best = v;
            best_k = k;
        }
    }
    uint32_t cut = pos_end - (uint32_t)(best_k * SEG_BLOCK);  // just past the quietest block
    *start = s->start;
    *end = cut;
    s->start = cut;
    s->voiced = best_k;  // the carried-over audio counts as voiced: it was mid-speech
    return 1;
}
