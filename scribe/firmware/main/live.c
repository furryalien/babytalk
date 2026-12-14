// The last lines written, numbered, for GET /api/live (the phone's live view polls it).
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define LIVE_N 32
#define LIVE_LEN 320

static char s_lines[LIVE_N][LIVE_LEN];
static uint32_t s_seq;  // number of the newest line (0: none yet)
static SemaphoreHandle_t s_mu;

void live_init(void) { s_mu = xSemaphoreCreateMutex(); }

void live_add(const char *line)
{
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_seq++;
    snprintf(s_lines[s_seq % LIVE_N], LIVE_LEN, "%s", line);
    xSemaphoreGive(s_mu);
}

size_t json_esc(const char *s, char *out, size_t cap)
{
    size_t w = 0;
    for (; *s && w + 7 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            out[w++] = '\\';
            out[w++] = (char)c;
        } else if (c < 0x20) {
            w += (size_t)snprintf(out + w, cap - w, "\\u%04x", c);
        } else {
            out[w++] = (char)c;
        }
    }
    out[w] = 0;
    return w;
}

uint32_t live_json(uint32_t after, char *out, size_t cap)
{
    xSemaphoreTake(s_mu, portMAX_DELAY);
    uint32_t newest = s_seq;
    uint32_t first = newest > LIVE_N - 1 ? newest - (LIVE_N - 1) : 1;
    if (after + 1 > first) first = after + 1;
    size_t w = (size_t)snprintf(out, cap, "[");
    char esc[LIVE_LEN * 2];
    for (uint32_t i = first; i <= newest && w + 16 < cap; i++) {
        json_esc(s_lines[i % LIVE_N], esc, sizeof(esc));
        int k = snprintf(out + w, cap - w, "%s{\"seq\":%u,\"line\":\"%s\"}", i > first ? "," : "", (unsigned)i, esc);
        if (k < 0 || (size_t)k >= cap - w - 2) break;
        w += (size_t)k;
    }
    snprintf(out + w, cap - w, "]");
    xSemaphoreGive(s_mu);
    return newest;
}
