#include "tfile.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static int local_tm(int64_t wall_ms, struct tm *tm)
{
    if (wall_ms < SCRIBE_EPOCH_MIN_MS) return -1;
    time_t t = (time_t)(wall_ms / 1000);
    return localtime_r(&t, tm) ? 0 : -1;
}

void tfile_day(int64_t wall_ms, char *out, size_t cap)
{
    struct tm tm;
    if (local_tm(wall_ms, &tm)) {
        snprintf(out, cap, "undated");
        return;
    }
    snprintf(out, cap, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
}

void tfile_stamp(int64_t wall_ms, int64_t up_ms, char *out, size_t cap)
{
    struct tm tm;
    if (local_tm(wall_ms, &tm)) {
        long s = (long)((up_ms < 0 ? 0 : up_ms) / 1000);
        snprintf(out, cap, "+%02ld:%02ld:%02ld", s / 3600, (s / 60) % 60, s % 60);
        return;
    }
    snprintf(out, cap, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
}

int tfile_mkdirs(const char *path)
{
    char p[256];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(p)) return -1;
    memcpy(p, path, n + 1);
    for (size_t i = 1; i <= n; i++) {
        if (p[i] == '/' || p[i] == 0) {
            char c = p[i];
            p[i] = 0;
            struct stat st;
            if (stat(p, &st) != 0 && mkdir(p, 0775) != 0 && errno != EEXIST) return -1;
            p[i] = c;
        }
    }
    return 0;
}

size_t tfile_tidy(char *s)
{
    size_t w = 0;
    int space = 1;  // drops leading spaces
    for (size_t r = 0; s[r]; r++) {
        char c = s[r];
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        if (c == ' ') {
            if (!space) s[w++] = ' ';
            space = 1;
        } else {
            s[w++] = c;
            space = 0;
        }
    }
    if (w && s[w - 1] == ' ') w--;
    s[w] = 0;
    return w;
}

int tfile_append(const char *dir, const char *device, int64_t wall_ms, int64_t up_ms,
                 const char *text, char *line_out, size_t line_cap)
{
    char day[16], stamp[16], path[256];
    tfile_day(wall_ms, day, sizeof(day));
    tfile_stamp(wall_ms, up_ms, stamp, sizeof(stamp));
    if (tfile_mkdirs(dir)) return -1;
    snprintf(path, sizeof(path), "%s/%s.txt", dir, day);
    FILE *f = fopen(path, "a");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0) {
        struct tm tm;
        char zone[16] = "";
        if (!local_tm(wall_ms, &tm)) strftime(zone, sizeof(zone), "%z", &tm);
        if (zone[0]) {
            fprintf(f, "# BabyTalk Scribe transcript, %s, device \"%s\", local time UTC%s\n", day,
                    device ? device : "", zone);
        } else {
            fprintf(f, "# BabyTalk Scribe transcript, device \"%s\", clock not set: times are since listening began\n",
                    device ? device : "");
        }
    }
    int rc = fprintf(f, "[%s] %s\n", stamp, text) < 0 ? -1 : 0;
    if (fclose(f)) rc = -1;
    if (line_out && line_cap) snprintf(line_out, line_cap, "[%s] %s", stamp, text);
    return rc;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

int wav_write(const char *path, const int16_t *pcm, int n, int rate)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                     16, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 16, 0,
                     'd', 'a', 't', 'a', 0, 0, 0, 0};
    put32(h + 4, 36 + (uint32_t)n * 2);
    put32(h + 24, (uint32_t)rate);
    put32(h + 28, (uint32_t)rate * 2);
    put32(h + 40, (uint32_t)n * 2);
    int rc = 0;
    // samples are little endian on every platform this runs on (Xtensa, ARM, x86)
    if (fwrite(h, 1, 44, f) != 44 || fwrite(pcm, 2, (size_t)n, f) != (size_t)n) rc = -1;
    if (fclose(f)) rc = -1;
    return rc;
}

int tfile_wav(const char *dir, int64_t wall_ms, int64_t up_ms, const int16_t *pcm, int n)
{
    char day[16], stamp[16], path[256];
    tfile_day(wall_ms, day, sizeof(day));
    tfile_stamp(wall_ms, up_ms, stamp, sizeof(stamp));
    snprintf(path, sizeof(path), "%s/%s", dir, day);
    if (tfile_mkdirs(path)) return -1;
    // "09:41:07" -> "094107", "+01:02:03" -> "u010203"
    char name[16];
    size_t k = 0;
    for (const char *c = stamp; *c && k < sizeof(name) - 1; c++) {
        if (*c == '+') name[k++] = 'u';
        else if (*c != ':') name[k++] = *c;
    }
    name[k] = 0;
    size_t len = strlen(path);
    snprintf(path + len, sizeof(path) - len, "/%s.wav", name);
    // two stretches in one second: don't overwrite the first
    struct stat st;
    for (int i = 2; stat(path, &st) == 0 && i < 10; i++)
        snprintf(path + len, sizeof(path) - len, "/%s_%d.wav", name, i);
    return wav_write(path, pcm, n, 16000);
}
