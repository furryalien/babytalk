// BabyTalk Scribe on a computer: the same pipeline the board and the phone run.
//
//   scribe_host --model M.mmrt [--out DIR] [--start "2026-12-14 09:00:00"] in.wav ...
//       Transcribe recordings as if they were heard live from --start (default: now),
//       writing DIR/<day>.txt exactly as the board would. WAVs of any rate are resampled.
//   arecord -q -f S16_LE -r 16000 -c 1 | scribe_host --model M.mmrt --stdin [--out DIR]
//       Live: raw 16 kHz mono s16 on stdin, the real clock, a worker thread.
//
// Other options: --config scribe.cfg (VAD settings, device, keep_audio), --keep-audio,
// --quiet (no lines on stdout), --stats.
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cfg.h"
#include "scribe.h"
#include "stt_port.h"
#include "tfile.h"

typedef struct {
    stt_port_t *eng;
    int64_t sim_start_ms;  // file mode: wall time of sample 0
    uint64_t fed;          // file mode: samples fed so far
    int live, quiet;
} host_t;

static int transcribe(void *ctx, const int16_t *pcm, int n, char *text, size_t cap)
{
    return stt_port_run(((host_t *)ctx)->eng, pcm, n, text, cap);
}

static int64_t real_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int64_t now_ms(void *ctx)
{
    host_t *h = (host_t *)ctx;
    return h->live ? real_ms() : h->sim_start_ms + (int64_t)(h->fed * 1000 / SCRIBE_RATE);
}

// Live mode on a terminal: a level meter on stderr's last line, cleared before each line.
static pthread_mutex_t g_term = PTHREAD_MUTEX_INITIALIZER;
static int g_meter;  // a meter line is showing

static void meter_clear(void)
{
    if (g_meter) {
        fputs("\r\033[K", stderr);
        g_meter = 0;
    }
}

static void on_line(void *ctx, const char *line, int64_t wall_ms)
{
    (void)wall_ms;
    if (!((host_t *)ctx)->quiet) {
        pthread_mutex_lock(&g_term);
        meter_clear();
        printf("%s\n", line);
        fflush(stdout);
        pthread_mutex_unlock(&g_term);
    }
}

static void meter_show(const scribe_stats_t *st)
{
    char bar[41];
    int n = (int)((st->level_db + 90.0f) * 40.0f / 90.0f), f = (int)((st->floor_db + 90.0f) * 40.0f / 90.0f);
    for (int i = 0; i < 40; i++) bar[i] = i == f ? '|' : i < n ? '#' : '.';
    bar[40] = 0;
    pthread_mutex_lock(&g_term);
    fprintf(stderr, "\r\033[K%s %4.0f dB  room %4.0f dB  %s", bar, st->level_db, st->floor_db,
            st->in_speech ? "hearing speech" : "listening");
    g_meter = 1;
    pthread_mutex_unlock(&g_term);
}

// Live mode: say once if the microphone can't work, instead of quietly writing nothing.
static void level_check(const scribe_stats_t *st, double secs, int *warned)
{
    if (*warned || secs < 4.0) return;
    const char *why = NULL;
    if (st->floor_db > -30.0f)
        why = "is loud even when the room is quiet, so speech can't stand out above it.\n"
              "  Its input gain is too high: turn the microphone level / mic boost down\n"
              "  (Linux: alsamixer, or pavucontrol -> Input Devices) until the room reads\n"
              "  about -50 dB, then speak: speech should reach -30 to -15 dB.";
    else if (st->level_db < -85.0f && st->floor_db < -85.0f)
        why = "gives silence: it may be muted, or not the input you meant.";
    if (!why) return;
    *warned = 1;
    pthread_mutex_lock(&g_term);
    meter_clear();
    fprintf(stderr, "\nThe microphone (room %.0f dB below full scale) %s\n\n", -st->floor_db, why);
    pthread_mutex_unlock(&g_term);
}

static void *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = n > 0 ? malloc((size_t)n + 1) : NULL;
    if (p && fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        p = NULL;
    }
    fclose(f);
    if (p) ((char *)p)[n] = 0;
    *size = (size_t)n;
    return p;
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

// PCM16 WAV (any rate, any channels) -> 16 kHz mono. NULL if unsupported.
static int16_t *load_wav(const char *path, int *n_out)
{
    size_t size;
    uint8_t *b = (uint8_t *)read_file(path, &size);
    if (!b || size < 12 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) {
        free(b);
        return NULL;
    }
    int ch = 0, rate = 0, bits = 0;
    const uint8_t *data = NULL;
    size_t data_n = 0;
    for (size_t at = 12; at + 8 <= size;) {
        uint32_t len = le32(b + at + 4);
        if (!memcmp(b + at, "fmt ", 4) && len >= 16) {
            ch = le16(b + at + 10);
            rate = (int)le32(b + at + 12);
            bits = le16(b + at + 22);
            if (le16(b + at + 8) != 1 && le16(b + at + 8) != 0xFFFE) bits = 0;
        } else if (!memcmp(b + at, "data", 4)) {
            data = b + at + 8;
            data_n = len <= size - at - 8 ? len : size - at - 8;
        }
        at += 8 + len + (len & 1);
    }
    if (!data || bits != 16 || ch < 1 || rate < 4000) {
        fprintf(stderr, "%s: need 16-bit PCM WAV\n", path);
        free(b);
        return NULL;
    }
    size_t frames = data_n / (2 * (size_t)ch);
    size_t n = (size_t)((double)frames * SCRIBE_RATE / rate);
    int16_t *out = (int16_t *)malloc((n ? n : 1) * 2);
    for (size_t i = 0; i < n; i++) {  // linear interpolation, channels averaged
        double x = (double)i * rate / SCRIBE_RATE;
        size_t i0 = (size_t)x;
        double fr = x - (double)i0;
        size_t i1 = i0 + 1 < frames ? i0 + 1 : i0;
        double v0 = 0, v1 = 0;
        for (int c = 0; c < ch; c++) {
            v0 += (int16_t)le16(data + (i0 * ch + c) * 2);
            v1 += (int16_t)le16(data + (i1 * ch + c) * 2);
        }
        double v = (v0 + (v1 - v0) * fr) / ch;
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
    free(b);
    *n_out = (int)n;
    return out;
}

static volatile int g_stop;
static volatile sig_atomic_t g_interrupted;

// Ctrl-C in live mode: stop reading, but still transcribe what was heard. A second one quits.
static void on_sigint(int sig)
{
    (void)sig;
    g_interrupted = 1;
}

static void *worker(void *arg)
{
    scribe_t *s = (scribe_t *)arg;
    while (!g_stop) {
        if (!scribe_step(s)) usleep(20000);
    }
    while (scribe_step(s)) {}
    return NULL;
}

static int64_t parse_start(const char *v)
{
    struct tm tm = {0};
    if (!strptime(v, "%Y-%m-%d %H:%M:%S", &tm)) return -2;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm) * 1000;
}

static void usage(void)
{
    fprintf(stderr,
            "usage: scribe_host --model M.mmrt [--out DIR] [--start \"YYYY-MM-DD HH:MM:SS\"]\n"
            "                   [--config scribe.cfg] [--keep-audio] [--quiet] [--stats] in.wav ...\n"
            "       --lm english.slm   decode with a word language model (beam search)\n"
            "       --beam N --alpha A --beta B --unk U   beam search settings\n"
            "       scribe_host --model M.mmrt --stdin [--out DIR]   (raw 16 kHz mono s16le)\n");
}

int main(int argc, char **argv)
{
    const char *model = NULL, *out = "transcripts", *start = NULL, *cfg_path = NULL, *lm_path = NULL;
    ctc_beam_opts_t bo;
    ctc_beam_defaults(&bo);
    int use_stdin = 0, keep = -1, stats = 0, quiet = 0;
    int first_file = argc;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--model") && i + 1 < argc) model = argv[++i];
        else if (!strcmp(a, "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(a, "--start") && i + 1 < argc) start = argv[++i];
        else if (!strcmp(a, "--config") && i + 1 < argc) cfg_path = argv[++i];
        else if (!strcmp(a, "--lm") && i + 1 < argc) lm_path = argv[++i];
        else if (!strcmp(a, "--beam") && i + 1 < argc) bo.beam = atoi(argv[++i]);
        else if (!strcmp(a, "--alpha") && i + 1 < argc) bo.alpha = strtof(argv[++i], NULL);
        else if (!strcmp(a, "--beta") && i + 1 < argc) bo.beta = strtof(argv[++i], NULL);
        else if (!strcmp(a, "--unk") && i + 1 < argc) bo.unk = strtof(argv[++i], NULL);
        else if (!strcmp(a, "--stdin")) use_stdin = 1;
        else if (!strcmp(a, "--keep-audio")) keep = 1;
        else if (!strcmp(a, "--stats")) stats = 1;
        else if (!strcmp(a, "--quiet")) quiet = 1;
        else if (a[0] == '-' && a[1] == '-') {
            usage();
            return 2;
        } else {
            first_file = i;
            break;
        }
    }
    if (!model || (!use_stdin && first_file >= argc)) {
        usage();
        return 2;
    }
    scribe_cfg_t cfg;
    cfg_defaults(&cfg);
    if (cfg_path) {
        size_t n;
        char *t = (char *)read_file(cfg_path, &n);
        if (!t) {
            fprintf(stderr, "can't read %s\n", cfg_path);
            return 1;
        }
        cfg_parse(&cfg, t);
        free(t);
    }
    if (keep >= 0) cfg.keep_audio = keep;

    size_t img_n;
    void *img = read_file(model, &img_n);
    host_t h = {0};
    h.eng = img ? stt_port_open(img, img_n) : NULL;
    if (!h.eng) {
        fprintf(stderr, "%s: not a model\n", model);
        return 1;
    }
    size_t mb;
    const char *fmt = stt_port_format(h.eng, &mb);
    fprintf(stderr, "model %s: %s, %.1f MB\n", model, fmt, mb / 1048576.0);
    void *lm_img = NULL;
    if (lm_path && strcmp(lm_path, "none")) {
        size_t lm_n;
        lm_img = read_file(lm_path, &lm_n);
        if (!lm_img || stt_port_set_lm(h.eng, lm_img, lm_n, &bo)) {
            fprintf(stderr, "%s: not a language model (.slm)\n", lm_path);
            return 1;
        }
        ctc_lm_t info;
        ctc_lm_open(&info, lm_img, lm_n);
        fprintf(stderr, "language model %s: %u words, %u word pairs\n", lm_path, info.n_words, info.n_bigrams);
    }
    h.live = use_stdin;
    h.quiet = quiet;
    h.sim_start_ms = start ? parse_start(start) : real_ms();
    if (h.sim_start_ms == -2) {
        fprintf(stderr, "--start: want \"YYYY-MM-DD HH:MM:SS\"\n");
        return 2;
    }

    scribe_opts_t o = {0};
    o.transcribe = transcribe;
    o.now_ms = now_ms;
    o.on_line = on_line;
    o.ctx = &h;
    o.dir = out;
    o.device = cfg.device;
    o.keep_audio = cfg.keep_audio;
    o.vad = &cfg.vad;
    scribe_t *s = scribe_new(&o);
    if (!s) return 1;

    if (use_stdin) {
        pthread_t th;
        pthread_create(&th, NULL, worker, s);
        int16_t buf[1600];
        ssize_t got;
        struct sigaction sa = {0};
        sa.sa_handler = on_sigint;
        sa.sa_flags = SA_RESETHAND;  // no SA_RESTART: read() returns, and the next Ctrl-C kills
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        const int tty = isatty(2) && !quiet;
        uint64_t heard = 0, shown = 0;
        int warned = 0;
        while (!g_interrupted && (got = read(0, buf, sizeof(buf))) > 0) {
            scribe_feed(s, buf, (int)(got / 2));
            heard += (uint64_t)(got / 2);
            if (heard - shown >= SCRIBE_RATE / 5) {  // 5 times a second
                shown = heard;
                scribe_stats_t st;
                scribe_stats(s, &st);
                level_check(&st, heard / (double)SCRIBE_RATE, &warned);
                if (tty) meter_show(&st);
            }
        }
        pthread_mutex_lock(&g_term);
        meter_clear();
        pthread_mutex_unlock(&g_term);
        if (g_interrupted) fprintf(stderr, "stopping: writing what was still being heard...\n");
        scribe_flush(s);
        g_stop = 1;
        pthread_join(th, NULL);
    } else {
        double audio_s = 0, cpu_s = 0;
        for (int i = first_file; i < argc; i++) {
            int n;
            int16_t *pcm = load_wav(argv[i], &n);
            if (!pcm) return 1;
            for (int at = 0; at < n; at += 1600) {  // 100 ms at a time, as a mic would
                int k = n - at < 1600 ? n - at : 1600;
                h.fed += (uint64_t)k;
                scribe_feed(s, pcm + at, k);
                while (scribe_step(s)) {
                    scribe_stats_t st;
                    scribe_stats(s, &st);
                    cpu_s += st.last_ms / 1000.0;
                }
            }
            audio_s += n / (double)SCRIBE_RATE;
            free(pcm);
        }
        scribe_flush(s);
        while (scribe_step(s)) {}
        if (stats) fprintf(stderr, "audio %.1f s, transcribing %.2f s (%.0fx real time)\n", audio_s, cpu_s,
                           cpu_s > 0 ? audio_s / cpu_s : 0);
    }
    if (stats) {
        scribe_stats_t st;
        scribe_stats(s, &st);
        fprintf(stderr, "stretches %u, lines %u, no words %u, skipped %u, write errors %u\n", st.stretches,
                st.lines, st.empty, st.skipped, st.write_errors);
    }
    scribe_free(s);
    stt_port_close(h.eng);
    free(img);
    free(lm_img);
    return 0;
}
