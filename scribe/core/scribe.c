#include "scribe.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "tfile.h"

#define RING_MASK (SCRIBE_RING_SAMPLES - 1u)

typedef struct {
    uint32_t start, end;  // sample positions
    int64_t wall_ms;      // wall clock at start (< SCRIBE_EPOCH_MIN_MS: not set)
} item_t;

struct scribe {
    scribe_opts_t o;
    char dir[200], device[32];
    seg_params_t vad;
    seg_t seg;                 // audio thread
    int16_t *ring;
    _Atomic uint32_t head;     // samples ever written
    uint32_t pos;              // audio thread: next block to look at
    uint32_t partial;          // audio thread: samples of an incomplete block
    int64_t anchor_wall;       // audio thread: wall clock at sample anchor_pos
    uint32_t anchor_pos;
    item_t q[SCRIBE_QUEUE];
    _Atomic uint32_t q_head, q_tail;  // pushed / popped (free-running)
    _Atomic uint32_t lost;     // stretches the audio thread couldn't queue
    uint32_t lost_seen;        // worker: lost already reported
    int16_t *buf;              // worker: one stretch
    int buf_cap;
    char text[SCRIBE_LINE_MAX];
    _Atomic int keep_audio;
    scribe_stats_t st;         // counters written by their own thread
};

static void *dflt_alloc(size_t n) { return malloc(n); }
static void dflt_free(void *p) { free(p); }

scribe_t *scribe_new(const scribe_opts_t *opts)
{
    void *(*al)(size_t) = opts->alloc ? opts->alloc : dflt_alloc;
    scribe_t *s = (scribe_t *)al(sizeof(scribe_t));
    if (!s) return NULL;
    memset(s, 0, sizeof(*s));
    s->o = *opts;
    if (!s->o.alloc) s->o.alloc = dflt_alloc;
    if (!s->o.release) s->o.release = dflt_free;
    snprintf(s->dir, sizeof(s->dir), "%s", opts->dir ? opts->dir : ".");
    snprintf(s->device, sizeof(s->device), "%s", opts->device ? opts->device : "scribe");
    if (opts->vad) {
        s->vad = *opts->vad;
    } else {
        seg_defaults(&s->vad);
    }
    // one stretch must fit well inside the ring
    if (s->vad.max_samples > (int)(SCRIBE_RING_SAMPLES / 4)) s->vad.max_samples = SCRIBE_RING_SAMPLES / 4;
    seg_init(&s->seg, &s->vad);
    s->buf_cap = s->vad.max_samples + s->vad.pre_samples + 4 * SEG_BLOCK;
    s->ring = (int16_t *)s->o.alloc(SCRIBE_RING_SAMPLES * sizeof(int16_t));
    s->buf = (int16_t *)s->o.alloc((size_t)s->buf_cap * sizeof(int16_t));
    if (!s->ring || !s->buf) {
        scribe_free(s);
        return NULL;
    }
    atomic_store(&s->keep_audio, opts->keep_audio);
    s->anchor_wall = -1;
    s->st.floor_db = s->st.level_db = -90.0f;
    return s;
}

void scribe_free(scribe_t *s)
{
    if (!s) return;
    void (*rel)(void *) = s->o.release;
    if (s->ring) rel(s->ring);
    if (s->buf) rel(s->buf);
    rel(s);
}

void scribe_set_keep_audio(scribe_t *s, int on) { atomic_store(&s->keep_audio, on ? 1 : 0); }

static void push(scribe_t *s, uint32_t start, uint32_t end)
{
    s->st.stretches++;
    uint32_t h = atomic_load_explicit(&s->q_head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&s->q_tail, memory_order_acquire);
    if (h - t >= SCRIBE_QUEUE) {
        atomic_fetch_add(&s->lost, 1);
        return;
    }
    item_t *it = &s->q[h % SCRIBE_QUEUE];
    it->start = start;
    it->end = end;
    // wall time of `start`, from the clock reading taken with the last feed
    if (s->anchor_wall >= SCRIBE_EPOCH_MIN_MS) {
        it->wall_ms = s->anchor_wall - (int64_t)(int32_t)(s->anchor_pos - start) * 1000 / SCRIBE_RATE;
    } else {
        it->wall_ms = -1;
    }
    atomic_store_explicit(&s->q_head, h + 1, memory_order_release);
}

static void run_blocks(scribe_t *s, uint32_t head)
{
    while (head - s->pos >= SEG_BLOCK) {
        int16_t blk[SEG_BLOCK];
        for (int i = 0; i < SEG_BLOCK; i++) blk[i] = s->ring[(s->pos + (uint32_t)i) & RING_MASK];
        s->pos += SEG_BLOCK;
        uint32_t a, b;
        if (seg_push(&s->seg, seg_block_db(blk, SEG_BLOCK), s->pos, &a, &b)) push(s, a, b);
    }
    s->st.level_db = s->seg.level_db;
    s->st.floor_db = s->seg.floor_db;
    s->st.in_speech = s->seg.in_speech;
}

void scribe_feed(scribe_t *s, const int16_t *pcm, int n)
{
    uint32_t h = atomic_load_explicit(&s->head, memory_order_relaxed);
    for (int i = 0; i < n; i++) s->ring[(h + (uint32_t)i) & RING_MASK] = pcm[i];
    h += (uint32_t)n;
    atomic_store_explicit(&s->head, h, memory_order_release);
    s->anchor_wall = s->o.now_ms ? s->o.now_ms(s->o.ctx) : -1;
    s->anchor_pos = h;
    run_blocks(s, h);
}

void scribe_flush(scribe_t *s)
{
    if (!s->seg.in_speech) return;
    uint32_t h = atomic_load(&s->head);
    // pretend the room went quiet: hang_blocks of silence end the stretch
    seg_t *g = &s->seg;
    const float floor_db = g->floor_db;
    uint32_t pos = s->pos;
    for (int i = 0; i < g->p.hang_blocks && g->in_speech; i++) {
        uint32_t a, b;
        pos += SEG_BLOCK;
        if (seg_push(g, -120.0f, pos, &a, &b)) {
            if (b - a > h - a) b = h;  // the end can't be past the audio we have
            push(s, a, b);
        }
    }
    g->floor_db = floor_db;  // the made-up silence says nothing about the room
}

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void write_line(scribe_t *s, int64_t wall, int64_t up, const char *text)
{
    char line[SCRIBE_LINE_MAX + 16];
    if (tfile_append(s->dir, s->device, wall, up, text, line, sizeof(line))) {
        s->st.write_errors++;
        return;
    }
    s->st.lines++;
    snprintf(s->st.last_line, sizeof(s->st.last_line), "%s", line);
    if (s->o.on_line) s->o.on_line(s->o.ctx, line, wall);
}

int scribe_step(scribe_t *s)
{
    uint32_t t = atomic_load_explicit(&s->q_tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&s->q_head, memory_order_acquire);
    if (t == h) return 0;
    item_t it = s->q[t % SCRIBE_QUEUE];
    atomic_store_explicit(&s->q_tail, t + 1, memory_order_release);
    s->st.queued = h - t - 1;

    const int64_t up = (int64_t)it.start * 1000 / SCRIBE_RATE;  // since listening began (wraps at 74 h)
    uint32_t lost = atomic_load(&s->lost);
    if (lost != s->lost_seen) {
        snprintf(s->text, sizeof(s->text), "(%u stretch%s of speech not transcribed: the transcriber fell behind)",
                 (unsigned)(lost - s->lost_seen), lost - s->lost_seen == 1 ? "" : "es");
        s->st.skipped += lost - s->lost_seen;
        s->lost_seen = lost;
        write_line(s, it.wall_ms, up, s->text);
    }

    uint32_t n = it.end - it.start;
    if (n > (uint32_t)s->buf_cap) n = (uint32_t)s->buf_cap;
    for (uint32_t i = 0; i < n; i++) s->buf[i] = s->ring[(it.start + i) & RING_MASK];
    // the audio thread may have lapped the ring while we copied: then the copy is garbage
    uint32_t head = atomic_load_explicit(&s->head, memory_order_acquire);
    if (head - it.start > SCRIBE_RING_SAMPLES) {
        s->st.skipped++;
        write_line(s, it.wall_ms, up, "(speech not transcribed: the transcriber fell behind)");
        return 1;
    }

    int64_t t0 = mono_ms();
    s->text[0] = 0;
    int rc = s->o.transcribe ? s->o.transcribe(s->o.ctx, s->buf, (int)n, s->text, sizeof(s->text)) : -1;
    s->st.last_ms = (float)(mono_ms() - t0);
    s->st.last_audio_ms = n * 1000.0f / SCRIBE_RATE;
    if (rc != 0 || tfile_tidy(s->text) == 0) {
        s->st.empty++;
        return 1;
    }
    write_line(s, it.wall_ms, up, s->text);
    if (atomic_load(&s->keep_audio) && tfile_wav(s->dir, it.wall_ms, up, s->buf, (int)n)) s->st.write_errors++;
    return 1;
}

void scribe_stats(scribe_t *s, scribe_stats_t *st)
{
    *st = s->st;
    st->queued = atomic_load(&s->q_head) - atomic_load(&s->q_tail);
}
