// Headless checks of scribe/core (make check): no model, no mic. A stand-in transcriber
// names each stretch by its length, so the tests see exactly what the pipeline cut.
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "ctcdec.h"
#include "scribe.h"
#include "seg.h"
#include "tfile.h"

static int g_fail, g_pass;
#define CHECK(c, ...)                                                   \
    do {                                                                \
        if (c) {                                                        \
            g_pass++;                                                   \
        } else {                                                        \
            g_fail++;                                                   \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c);          \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

static uint32_t rng = 12345;
static float noise(void)
{
    rng = rng * 1664525u + 1013904223u;
    return ((rng >> 9) / 8388608.0f) * 2.0f - 1.0f;
}

// Synthetic room: noise at `bg` amplitude, with "speech" (a warbling tone) in [a, b) seconds.
typedef struct {
    double a, b;
} burst_t;
static int16_t *room(double secs, const burst_t *bursts, int nb, float bg, float amp, int *n_out)
{
    int n = (int)(secs * 16000);
    int16_t *p = (int16_t *)malloc((size_t)n * 2);
    for (int i = 0; i < n; i++) {
        double t = i / 16000.0, v = bg * noise();
        for (int k = 0; k < nb; k++)
            if (t >= bursts[k].a && t < bursts[k].b) v += amp * sin(2 * M_PI * (180 + 40 * sin(t * 7)) * t);
        p[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    *n_out = n;
    return p;
}

// ------------------------------------------------------------------ the segmenter
static int run_seg(const int16_t *p, int n, const seg_params_t *pp, uint32_t *st, uint32_t *en, int max)
{
    seg_t s;
    seg_init(&s, pp);
    int k = 0;
    for (int at = 0; at + SEG_BLOCK <= n; at += SEG_BLOCK) {
        uint32_t a, b;
        if (seg_push(&s, seg_block_db(p + at, SEG_BLOCK), (uint32_t)(at + SEG_BLOCK), &a, &b) && k < max) {
            st[k] = a;
            en[k] = b;
            k++;
        }
    }
    return k;
}

static void test_seg(void)
{
    burst_t b[] = {{2.0, 3.5}, {5.0, 5.05}, {7.0, 9.0}};  // speech, a click, speech
    int n;
    int16_t *p = room(12, b, 3, 60, 6000, &n);
    uint32_t st[8], en[8];
    int k = run_seg(p, n, NULL, st, en, 8);
    CHECK(k == 2, "two stretches, the click dropped (got %d)", k);
    if (k == 2) {
        CHECK(st[0] / 16000.0 > 1.6 && st[0] / 16000.0 < 2.0, "first starts with pre-roll (%.2f s)", st[0] / 16000.0);
        CHECK(en[0] / 16000.0 > 3.5 && en[0] / 16000.0 < 3.8, "first ends after the speech (%.2f s)", en[0] / 16000.0);
        CHECK(st[1] / 16000.0 > 6.6 && en[1] / 16000.0 > 9.0, "second covers 7..9 s (%.2f..%.2f)", st[1] / 16000.0,
              en[1] / 16000.0);
    }
    free(p);

    // a 40 s monologue with short breaths: cut into <= 15 s pieces, end to end
    burst_t m[40];
    for (int i = 0; i < 40; i++) m[i] = (burst_t){1.0 + i, 1.0 + i + 0.92};
    p = room(44, m, 40, 60, 6000, &n);
    k = run_seg(p, n, NULL, st, en, 8);
    CHECK(k >= 3, "long speech is cut (got %d pieces)", k);
    int contiguous = 1, short_enough = 1;
    for (int i = 0; i < k; i++) {
        if (en[i] - st[i] > 15 * 16000) short_enough = 0;
        if (i && st[i] != en[i - 1]) contiguous = 0;
    }
    CHECK(short_enough, "every piece <= 15 s");
    CHECK(contiguous, "pieces are end to end: nothing lost, nothing twice");
    free(p);

    // a loud steady room (a fan): the floor follows it, nothing is speech
    p = room(20, NULL, 0, 3000, 0, &n);
    k = run_seg(p, n, NULL, st, en, 8);
    CHECK(k == 0, "steady noise is not speech (got %d)", k);
    free(p);

    // a dead-silent start (digital zeros), then a noisier room with sentences 1 s apart: the
    // stale floor must not glue the sentences into one long stretch
    {
        int n2;
        burst_t s5[5];
        for (int i = 0; i < 5; i++) s5[i] = (burst_t){3.0 + i * 3.0, 3.0 + i * 3.0 + 2.0};
        int16_t *q = room(18.5, s5, 5, 300, 6000, &n2);
        for (int i = 0; i < 16000 * 3 / 2; i++) q[i] = 0;
        k = run_seg(q, n2, NULL, st, en, 8);
        int max_len = 0;
        for (int i = 0; i < k; i++)
            if ((int)(en[i] - st[i]) > max_len) max_len = (int)(en[i] - st[i]);
        CHECK(k == 5, "after a silent start, five sentences stay five lines (got %d, longest %.1f s)", k,
              max_len / 16000.0);
        free(q);
    }

    // silence below min_db with a faint "speech": ignored
    burst_t f[] = {{2, 4}};
    p = room(6, f, 1, 1, 40, &n);
    k = run_seg(p, n, NULL, st, en, 8);
    CHECK(k == 0, "faint sound under min_db is ignored (got %d)", k);
    free(p);
}

// ------------------------------------------------------------------ files
static char g_dir[256];

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static char buf[1 << 16];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = 0;
    fclose(f);
    return buf;
}

static int64_t local_ms(int y, int mo, int d, int h, int mi, int s)
{
    struct tm tm = {0};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = s;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm) * 1000;
}

static void test_tfile(void)
{
    char b[64];
    tfile_day(local_ms(2026, 12, 14, 9, 41, 7), b, sizeof(b));
    CHECK(!strcmp(b, "2026-12-14"), "day name (%s)", b);
    tfile_stamp(local_ms(2026, 12, 14, 9, 41, 7), 0, b, sizeof(b));
    CHECK(!strcmp(b, "09:41:07"), "stamp (%s)", b);
    tfile_day(5000, b, sizeof(b));
    CHECK(!strcmp(b, "undated"), "clock not set (%s)", b);
    tfile_stamp(-1, 3723000, b, sizeof(b));
    CHECK(!strcmp(b, "+01:02:03"), "uptime stamp (%s)", b);

    char t[] = "  hello \n  world\t ";
    tfile_tidy(t);
    CHECK(!strcmp(t, "hello world"), "tidy (%s)", t);

    char path[300];
    snprintf(path, sizeof(path), "%s/t1", g_dir);
    CHECK(tfile_append(path, "kitchen", local_ms(2026, 12, 14, 9, 41, 7), 0, "hello there", NULL, 0) == 0, "append");
    tfile_append(path, "kitchen", local_ms(2026, 12, 14, 9, 41, 15), 0, "second line", NULL, 0);
    snprintf(path, sizeof(path), "%s/t1/2026-12-14.txt", g_dir);
    char *s = slurp(path);
    CHECK(s && !strncmp(s, "# BabyTalk Scribe transcript, 2026-12-14, device \"kitchen\"", 57), "header (%s)", s ? s : "");
    CHECK(s && strstr(s, "\n[09:41:07] hello there\n[09:41:15] second line\n"), "lines (%s)", s ? s : "");
}

static void test_cfg(void)
{
    scribe_cfg_t c, d;
    cfg_defaults(&c);
    int used = cfg_parse(&c,
                         "# comment\n"
                         "device = den  \n"
                         "wifi_ssid=Home Net\n"
                         "wifi_pass = p#ss word # trailing comment\n"
                         "tz = PST8PDT,M3.2.0,M11.1.0\n"
                         "keep_audio = 1\n"
                         "mic_gain = 99\n"
                         "hang_ms = 800\n"
                         "bogus = 1\n");
    CHECK(used == 6, "keys used (%d)", used);
    CHECK(!strcmp(c.device, "den"), "device (%s)", c.device);
    CHECK(!strcmp(c.wifi_ssid, "Home Net"), "ssid with a space (%s)", c.wifi_ssid);
    CHECK(!strcmp(c.wifi_pass, "p#ss word"), "password with a # (%s)", c.wifi_pass);
    CHECK(c.keep_audio == 1 && c.mic_gain == 12, "out of range gain ignored (%d)", c.mic_gain);
    CHECK(c.vad.hang_blocks == 40, "hang_ms (%d)", c.vad.hang_blocks);
    static char txt[4096];
    cfg_format(&c, txt, sizeof(txt));
    cfg_defaults(&d);
    cfg_parse(&d, txt);
    CHECK(!strcmp(c.wifi_pass, d.wifi_pass) && !strcmp(c.tz, d.tz) && c.vad.hang_blocks == d.vad.hang_blocks &&
              c.keep_audio == d.keep_audio,
          "format -> parse round trip");
}

// ------------------------------------------------------------------ the pipeline
typedef struct {
    int64_t start_ms;
    uint64_t fed;
    int calls, empty_every;
} fake_t;

static int fake_tx(void *ctx, const int16_t *pcm, int n, char *text, size_t cap)
{
    (void)pcm;
    fake_t *f = (fake_t *)ctx;
    f->calls++;
    if (f->empty_every && f->calls % f->empty_every == 0) {
        text[0] = 0;  // the model heard no words
        return 0;
    }
    snprintf(text, cap, "  stretch of %.1f seconds ", n / 16000.0);
    return 0;
}
static int64_t fake_now(void *ctx)
{
    fake_t *f = (fake_t *)ctx;
    return f->start_ms < 0 ? -1 : f->start_ms + (int64_t)(f->fed * 1000 / 16000);
}

static void feed_all(scribe_t *s, fake_t *f, const int16_t *p, int n, int drain)
{
    for (int at = 0; at < n; at += 480) {
        int k = n - at < 480 ? n - at : 480;
        f->fed += (uint64_t)k;
        scribe_feed(s, p + at, k);
        if (drain) while (scribe_step(s)) {}
    }
}

static void test_pipeline(void)
{
    char dir[300];
    snprintf(dir, sizeof(dir), "%s/p1", g_dir);
    // two sentences either side of midnight
    burst_t b[] = {{1.0, 2.5}, {6.0, 7.0}};
    int n;
    int16_t *p = room(9, b, 2, 60, 6000, &n);
    fake_t f = {local_ms(2026, 12, 14, 23, 59, 55), 0, 0, 0};
    scribe_opts_t o = {0};
    o.transcribe = fake_tx;
    o.now_ms = fake_now;
    o.ctx = &f;
    o.dir = dir;
    o.device = "test";
    o.keep_audio = 1;
    scribe_t *s = scribe_new(&o);
    feed_all(s, &f, p, n, 1);
    scribe_flush(s);
    while (scribe_step(s)) {}
    scribe_stats_t st;
    scribe_stats(s, &st);
    CHECK(st.lines == 2, "two lines (%u)", st.lines);
    char path[400];
    snprintf(path, sizeof(path), "%s/2026-12-14.txt", dir);
    char *t = slurp(path);
    CHECK(t && strstr(t, "[23:59:55] stretch of "), "before midnight, stamped at its start (%s)", t ? t : "(none)");
    snprintf(path, sizeof(path), "%s/2026-12-15.txt", dir);
    t = slurp(path);
    CHECK(t && strstr(t, "[00:00:00] stretch of "), "after midnight, in the next day's file (%s)", t ? t : "(none)");
    snprintf(path, sizeof(path), "%s/2026-12-15/000000.wav", dir);
    struct stat sb;
    CHECK(stat(path, &sb) == 0 && sb.st_size > 44 + 16000 * 2, "audio kept as WAV (%s)", path);
    scribe_free(s);
    free(p);

    // no clock: undated.txt, stamped from the start of listening
    snprintf(dir, sizeof(dir), "%s/p2", g_dir);
    burst_t c[] = {{3.0, 4.0}};
    p = room(6, c, 1, 60, 6000, &n);
    fake_t g = {-1, 0, 0, 0};
    o.ctx = &g;
    o.dir = dir;
    o.keep_audio = 0;
    s = scribe_new(&o);
    feed_all(s, &g, p, n, 1);
    snprintf(path, sizeof(path), "%s/undated.txt", dir);
    t = slurp(path);
    CHECK(t && strstr(t, "[+00:00:02] stretch of"), "undated line (%s)", t ? t : "(none)");
    scribe_free(s);
    free(p);

    // a worker that can't keep up: the queue fills, the transcript says what was lost
    snprintf(dir, sizeof(dir), "%s/p3", g_dir);
    burst_t m[60];
    for (int i = 0; i < 60; i++) m[i] = (burst_t){1.0 + i * 1.5, 1.0 + i * 1.5 + 0.6};
    p = room(95, m, 60, 60, 6000, &n);
    fake_t h = {local_ms(2026, 12, 14, 12, 0, 0), 0, 0, 3};
    o.ctx = &h;
    o.dir = dir;
    s = scribe_new(&o);
    feed_all(s, &h, p, n, 0);  // nobody transcribes while the audio arrives
    while (scribe_step(s)) {}
    scribe_stats(s, &st);
    CHECK(st.stretches == 60, "60 stretches heard (%u)", st.stretches);
    CHECK(st.skipped > 0, "some skipped (%u)", st.skipped);
    CHECK(st.empty > 0, "empty results write nothing (%u)", st.empty);
    snprintf(path, sizeof(path), "%s/2026-12-14.txt", dir);
    t = slurp(path);
    CHECK(t && strstr(t, "not transcribed: the transcriber fell behind"), "the gap is in the transcript");
    scribe_free(s);
    free(p);
}

// The word-LM decoder: lookups in the shipped english.slm, and a spelling it fixes.
static void test_ctcdec(void)
{
    FILE *f = fopen("../lm/english.slm", "rb");
    CHECK(f != NULL, "lm/english.slm is there");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *img = malloc((size_t)n);
    CHECK(img && fread(img, 1, (size_t)n, f) == (size_t)n, "read the LM");
    fclose(f);
    ctc_lm_t lm;
    CHECK(ctc_lm_open(&lm, img, (size_t)n) == 0, "LM opens");
    CHECK(ctc_lm_open(&lm, img, 64) != 0, "a truncated LM is refused");
    char junk[64] = "SLM1 not really";
    CHECK(ctc_lm_open(&lm, junk, sizeof(junk)) != 0, "junk is refused");
    ctc_lm_open(&lm, img, (size_t)n);
    int hello = ctc_lm_word(&lm, "hello", 5), the = ctc_lm_word(&lm, "the", 3);
    CHECK(hello >= 0 && the >= 0, "common words are in it");
    CHECK(ctc_lm_word(&lm, "helllo", 6) < 0, "a misspelling isn't");
    CHECK(ctc_lm_word(&lm, "it's", 4) >= 0, "apostrophes are kept");
    int tea = ctc_lm_word(&lm, "tea", 3), cup = ctc_lm_word(&lm, "cup", 3);
    CHECK(tea >= 0 && cup >= 0 && ctc_lm_logp(&lm, ctc_lm_word(&lm, "of", 2), tea) > ctc_lm_logp(&lm, the, tea),
          "'of tea' beats 'the tea'");

    // pieces: 0 "hel", 1 "##llo", 2 "##lo", 3 "there", blank 4. The acoustic model slightly
    // prefers "##llo" (helllo); the dictionary should pick "hello".
    static const char *const vocab[] = {"hel", "##llo", "##lo", "there"};
    const int8_t y[] = {
        40, 0, 0, 0, 0,   // hel
        0, 0, 0, 0, 40,   // blank
        0, 21, 19, 0, 0,  // ##llo by a nose (0.5 nats, at 2^-2)
        0, 0, 0, 0, 40,   // blank
        0, 0, 0, 40, 0,   // there
    };
    char out[64];
    ctc_beam_opts_t o;
    ctc_beam_defaults(&o);
    ctc_beam(y, 5, 5, 4, -2, vocab, NULL, &o, out, sizeof(out));
    CHECK(strcmp(out, "helllo there") == 0, "without the LM: the model's spelling (got \"%s\")", out);
    ctc_beam(y, 5, 5, 4, -2, vocab, &lm, &o, out, sizeof(out));
    CHECK(strcmp(out, "hello there") == 0, "with the LM: a word (got \"%s\")", out);
    ctc_beam(y, 5, 5, 4, -2, vocab, &lm, &o, out, 8);
    CHECK(strlen(out) < 8, "output fits a small buffer (got \"%s\")", out);
    free(img);
}

int main(void)
{
    setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
    tzset();
    snprintf(g_dir, sizeof(g_dir), "/tmp/scribe-selftest-XXXXXX");
    char *tmpl = getenv("SCRIBE_TEST_DIR");
    if (tmpl) {
        snprintf(g_dir, sizeof(g_dir), "%s", tmpl);
        tfile_mkdirs(g_dir);
    } else if (!mkdtemp(g_dir)) {
        perror("mkdtemp");
        return 1;
    }
    test_seg();
    test_tfile();
    test_cfg();
    test_pipeline();
    test_ctcdec();
    printf("%d passed, %d failed (files in %s)\n", g_pass, g_fail, g_dir);
    return g_fail ? 1 : 0;
}
