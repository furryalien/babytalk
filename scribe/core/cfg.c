#include "cfg.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void cfg_defaults(scribe_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    snprintf(c->device, sizeof(c->device), "scribe");
    snprintf(c->tz, sizeof(c->tz), "UTC0");
    snprintf(c->ntp, sizeof(c->ntp), "pool.ntp.org");
    c->mic_gain = 12;
    c->lm = 1;
    seg_defaults(&c->vad);
}

static int set_str(char *dst, size_t cap, const char *v)
{
    if (strlen(v) >= cap) return -1;
    memcpy(dst, v, strlen(v) + 1);
    return 0;
}

static int to_int(const char *v, int lo, int hi, int *out)
{
    char *end;
    long x = strtol(v, &end, 10);
    if (end == v || *end || x < lo || x > hi) return -1;
    *out = (int)x;
    return 0;
}

static int to_float(const char *v, float lo, float hi, float *out)
{
    char *end;
    float x = strtof(v, &end);
    if (end == v || *end || x < lo || x > hi) return -1;
    *out = x;
    return 0;
}

int cfg_set(scribe_cfg_t *c, const char *k, const char *v)
{
    int i;
    if (!strcmp(k, "device")) return set_str(c->device, sizeof(c->device), v);
    if (!strcmp(k, "wifi_ssid")) return set_str(c->wifi_ssid, sizeof(c->wifi_ssid), v);
    if (!strcmp(k, "wifi_pass")) return set_str(c->wifi_pass, sizeof(c->wifi_pass), v);
    if (!strcmp(k, "tz")) return set_str(c->tz, sizeof(c->tz), v);
    if (!strcmp(k, "ntp")) return set_str(c->ntp, sizeof(c->ntp), v);
    if (!strcmp(k, "api_token")) return set_str(c->api_token, sizeof(c->api_token), v);
    if (!strcmp(k, "model")) return set_str(c->model, sizeof(c->model), v);
    if (!strcmp(k, "keep_audio")) return to_int(v, 0, 1, &c->keep_audio);
    if (!strcmp(k, "lm")) return to_int(v, 0, 1, &c->lm);
    if (!strcmp(k, "mic_gain")) return to_int(v, 0, 14, &c->mic_gain);
    if (!strcmp(k, "onset_db")) return to_float(v, 3.0f, 40.0f, &c->vad.onset_db);
    if (!strcmp(k, "min_db")) return to_float(v, -90.0f, 0.0f, &c->vad.min_db);
    if (!strcmp(k, "hang_ms")) {
        if (to_int(v, 100, 5000, &i)) return -1;
        c->vad.hang_blocks = i / 20;
        return 0;
    }
    if (!strcmp(k, "max_seconds")) {
        if (to_int(v, 2, 30, &i)) return -1;
        c->vad.max_samples = i * 16000;
        return 0;
    }
    return -1;
}

int cfg_parse(scribe_cfg_t *c, const char *text)
{
    int used = 0;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t n = eol ? (size_t)(eol - p) : strlen(p);
        char line[256];
        if (n < sizeof(line)) {
            memcpy(line, p, n);
            line[n] = 0;
            // a comment starts at a '#' that begins the line or follows a space: a '#'
            // inside a value (a password) is kept
            for (char *h = line; (h = strchr(h, '#')) != NULL; h++) {
                if (h == line || isspace((unsigned char)h[-1])) {
                    *h = 0;
                    break;
                }
            }
            char *eq = strchr(line, '=');
            if (eq) {
                *eq = 0;
                char *k = line, *v = eq + 1;
                while (isspace((unsigned char)*k)) k++;
                for (char *e = k + strlen(k); e > k && isspace((unsigned char)e[-1]);) *--e = 0;
                while (isspace((unsigned char)*v)) v++;
                for (char *e = v + strlen(v); e > v && isspace((unsigned char)e[-1]);) *--e = 0;
                if (*k && !cfg_set(c, k, v)) used++;
            }
        }
        p += n;
        if (*p == '\n') p++;
    }
    return used;
}

size_t cfg_format(const scribe_cfg_t *c, char *out, size_t cap)
{
    int n = snprintf(out, cap,
        "# BabyTalk Scribe settings. Edit on a computer, put the card back, reset the board.\n"
        "# '#' starts a comment.\n"
        "\n"
        "# Name in transcript headers, and the board's network name (<device>.local)\n"
        "device = %s\n"
        "\n"
        "# Wi-Fi: for the clock (NTP) and the phone app. Leave empty to stay offline.\n"
        "wifi_ssid = %s\n"
        "wifi_pass = %s\n"
        "\n"
        "# Time zone, POSIX form: UTC0, PST8PDT,M3.2.0,M11.1.0, CET-1CEST,M3.5.0,M10.5.0/3,\n"
        "# EST5EDT,M3.2.0,M11.1.0, AEST-10AEDT,M10.1.0,M4.1.0/3 ...\n"
        "tz = %s\n"
        "ntp = %s\n"
        "\n"
        "# The phone app's key for this board (made at first boot; change it to revoke)\n"
        "api_token = %s\n"
        "\n"
        "# Speech model: the name of a .mmrt file on this card to install at the next boot\n"
        "# (citrinet256_noisy_int8.mmrt, citrinet256_int8.mmrt, citrinet256_noisy_int4.mmrt,\n"
        "# citrinet256_int4.mmrt). Empty keeps the one in flash.\n"
        "model = %s\n"
        "\n"
        "# 1: check words against an English dictionary with word frequencies (fewer misspelt\n"
        "# words); 0: the model's raw spelling. Needs english.slm in flash (flash.sh puts it there).\n"
        "lm = %d\n"
        "\n"
        "# 1: also keep each stretch of speech as a WAV beside the transcript\n"
        "keep_audio = %d\n"
        "\n"
        "# Microphone gain 0..14 (about 3 dB a step; 12 suits a room, lower it if loud voices clip)\n"
        "mic_gain = %d\n"
        "\n"
        "# Speech detection: dB above the room's noise that counts as speech, the quietest\n"
        "# level that can (dBFS), the pause that ends a line, the longest line\n"
        "onset_db = %.0f\n"
        "min_db = %.0f\n"
        "hang_ms = %d\n"
        "max_seconds = %d\n",
        c->device, c->wifi_ssid, c->wifi_pass, c->tz, c->ntp, c->api_token, c->model, c->lm, c->keep_audio,
        c->mic_gain, c->vad.onset_db, c->vad.min_db, c->vad.hang_blocks * 20, c->vad.max_samples / 16000);
    if (n < 0) return 0;
    return (size_t)n < cap ? (size_t)n : cap - 1;
}
