// JNI for org.babytalk.scribe.Native: the shared scribe/core pipeline on a phone.
// The audio thread calls feed(), a worker thread calls step(); the model image is read into
// memory once (mmap'd, so it is paged from storage like the board reads it from flash).
#include <fcntl.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "scribe.h"
#include "stt_port.h"
#include "tfile.h"

typedef struct {
    void *img;
    size_t img_size;
    void *lm;  // the word language model (.slm), or NULL
    size_t lm_size;
    stt_port_t *eng;
    scribe_t *s;
    seg_params_t vad;
    char line[SCRIBE_LINE_MAX + 16];  // the line the last step() wrote
    int has_line;
} handle_t;

static int64_t now_ms(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int transcribe(void *ctx, const int16_t *pcm, int n, char *text, size_t cap)
{
    return stt_port_run(((handle_t *)ctx)->eng, pcm, n, text, cap);
}

static void on_line(void *ctx, const char *line, int64_t wall)
{
    (void)wall;
    handle_t *h = (handle_t *)ctx;
    strncpy(h->line, line, sizeof(h->line) - 1);
    h->line[sizeof(h->line) - 1] = 0;
    h->has_line = 1;
}

static void *map_file(const char *path, size_t *size)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    void *p = NULL;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (p == MAP_FAILED) p = NULL;
        *size = (size_t)st.st_size;
    }
    close(fd);
    return p;
}

static void free_handle(handle_t *h)
{
    if (!h) return;
    scribe_free(h->s);
    stt_port_close(h->eng);
    if (h->img) munmap(h->img, h->img_size);
    if (h->lm) munmap(h->lm, h->lm_size);
    free(h);
}

// "int4, 5.7 MB", or null if the file is not a model
JNIEXPORT jstring JNICALL Java_org_babytalk_scribe_Native_modelInfo(JNIEnv *env, jclass cls, jstring jpath)
{
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    size_t n = 0;
    void *img = map_file(path, &n);
    (*env)->ReleaseStringUTFChars(env, jpath, path);
    if (!img) return NULL;
    stt_port_t *e = stt_port_open(img, n);
    jstring r = NULL;
    if (e) {
        size_t bytes;
        const char *fmt = stt_port_format(e, &bytes);
        char buf[48];
        snprintf(buf, sizeof(buf), "%s, %.1f MB", fmt, bytes / 1048576.0);
        r = (*env)->NewStringUTF(env, buf);
        stt_port_close(e);
    }
    munmap(img, n);
    return r;
}

JNIEXPORT jlong JNICALL Java_org_babytalk_scribe_Native_open(JNIEnv *env, jclass cls, jstring jmodel, jstring jlm, jstring jdir,
                                                              jstring jdevice, jboolean keep_audio, jint hang_ms,
                                                              jfloat onset_db)
{
    handle_t *h = (handle_t *)calloc(1, sizeof(*h));
    if (!h) return 0;
    const char *model = (*env)->GetStringUTFChars(env, jmodel, NULL);
    h->img = map_file(model, &h->img_size);
    (*env)->ReleaseStringUTFChars(env, jmodel, model);
    if (!h->img || !(h->eng = stt_port_open(h->img, h->img_size))) {
        free_handle(h);
        return 0;
    }
    if (jlm) {  // a bad or missing LM file: greedy decoding, as without one
        const char *lm = (*env)->GetStringUTFChars(env, jlm, NULL);
        h->lm = map_file(lm, &h->lm_size);
        (*env)->ReleaseStringUTFChars(env, jlm, lm);
        if (h->lm && stt_port_set_lm(h->eng, h->lm, h->lm_size, NULL)) {
            munmap(h->lm, h->lm_size);
            h->lm = NULL;
        }
    }
    seg_defaults(&h->vad);
    if (hang_ms >= 100 && hang_ms <= 5000) h->vad.hang_blocks = hang_ms / 20;
    if (onset_db >= 3 && onset_db <= 40) h->vad.onset_db = onset_db;
    const char *dir = (*env)->GetStringUTFChars(env, jdir, NULL);
    const char *dev = (*env)->GetStringUTFChars(env, jdevice, NULL);
    scribe_opts_t o = {0};
    o.transcribe = transcribe;
    o.now_ms = now_ms;
    o.on_line = on_line;
    o.ctx = h;
    o.dir = dir;
    o.device = dev;
    o.keep_audio = keep_audio;
    o.vad = &h->vad;
    h->s = scribe_new(&o);  // copies dir and device
    (*env)->ReleaseStringUTFChars(env, jdir, dir);
    (*env)->ReleaseStringUTFChars(env, jdevice, dev);
    if (!h->s) {
        free_handle(h);
        return 0;
    }
    tzset();  // the phone's time zone, as it is now
    return (jlong)(intptr_t)h;
}

JNIEXPORT void JNICALL Java_org_babytalk_scribe_Native_close(JNIEnv *env, jclass cls, jlong jh)
{
    free_handle((handle_t *)(intptr_t)jh);
}

JNIEXPORT void JNICALL Java_org_babytalk_scribe_Native_feed(JNIEnv *env, jclass cls, jlong jh, jshortArray pcm, jint n)
{
    handle_t *h = (handle_t *)(intptr_t)jh;
    jshort *p = (*env)->GetPrimitiveArrayCritical(env, pcm, NULL);
    if (!p) return;
    scribe_feed(h->s, (const int16_t *)p, n);
    (*env)->ReleasePrimitiveArrayCritical(env, pcm, p, JNI_ABORT);
}

JNIEXPORT void JNICALL Java_org_babytalk_scribe_Native_flush(JNIEnv *env, jclass cls, jlong jh)
{
    scribe_flush(((handle_t *)(intptr_t)jh)->s);
}

// null: nothing queued; "": a stretch handled with no words; else the line written
JNIEXPORT jstring JNICALL Java_org_babytalk_scribe_Native_step(JNIEnv *env, jclass cls, jlong jh)
{
    handle_t *h = (handle_t *)(intptr_t)jh;
    h->has_line = 0;
    tzset();  // follow the phone across time zones
    if (!scribe_step(h->s)) return NULL;
    return (*env)->NewStringUTF(env, h->has_line ? h->line : "");
}

JNIEXPORT void JNICALL Java_org_babytalk_scribe_Native_setKeepAudio(JNIEnv *env, jclass cls, jlong jh, jboolean on)
{
    scribe_set_keep_audio(((handle_t *)(intptr_t)jh)->s, on);
}

// [stretches, lines, empty, skipped, write_errors, queued, level_db, floor_db, in_speech, last_ms, last_audio_ms]
JNIEXPORT jfloatArray JNICALL Java_org_babytalk_scribe_Native_stats(JNIEnv *env, jclass cls, jlong jh)
{
    scribe_stats_t st;
    scribe_stats(((handle_t *)(intptr_t)jh)->s, &st);
    jfloat v[11] = {(float)st.stretches, (float)st.lines, (float)st.empty, (float)st.skipped, (float)st.write_errors,
                    (float)st.queued, st.level_db, st.floor_db, (float)st.in_speech, st.last_ms, st.last_audio_ms};
    jfloatArray a = (*env)->NewFloatArray(env, 11);
    if (a) (*env)->SetFloatArrayRegion(env, a, 0, 11, v);
    return a;
}

// The day file name for now ("2026-12-14"), so the UI shows the same file the pipeline writes.
JNIEXPORT jstring JNICALL Java_org_babytalk_scribe_Native_today(JNIEnv *env, jclass cls)
{
    char d[16];
    tzset();
    tfile_day(now_ms(NULL), d, sizeof(d));
    return (*env)->NewStringUTF(env, d);
}
