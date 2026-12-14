// The board's HTTP API (port 80), used by the Android app and the page at /.
// Every /api call needs the api_token from scribe.cfg: "Authorization: Bearer <token>"
// or "?token=<token>".
//
//   GET  /api/status                  what the board is doing (JSON)
//   GET  /api/files[?dir=2026-12-14]  the day files (or one day's WAVs): [{name,size}]
//   GET  /api/file?name=N[&offset=B]  a file, from byte B (for syncing only what's new)
//   GET  /api/live?after=SEQ          lines written since SEQ: {"seq":S,"lines":[...]}
//   POST /api/time   epoch_ms=...&tz=...   set the clock (and time zone) from the phone
//   POST /api/config "key = value" lines   change settings, saved to scribe.cfg
//   POST /api/restart
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "app.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tfile.h"

static const char *TAG = "web";

static bool authorized(httpd_req_t *r)
{
    const char *want = g_cfg.api_token;
    if (!want[0]) return false;  // no token, no access (one is made at first boot)
    char got[80] = "";
    char hdr[96];
    if (httpd_req_get_hdr_value_str(r, "Authorization", hdr, sizeof(hdr)) == ESP_OK &&
        !strncmp(hdr, "Bearer ", 7)) {
        snprintf(got, sizeof(got), "%s", hdr + 7);
    } else {
        char q[256];
        if (httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK) httpd_query_key_value(q, "token", got, sizeof(got));
    }
    size_t n = strlen(want);
    if (strlen(got) != n) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (unsigned)(got[i] ^ want[i]);
    return diff == 0;
}

static esp_err_t deny(httpd_req_t *r)
{
    httpd_resp_set_status(r, "401 Unauthorized");
    httpd_resp_set_type(r, "application/json");
    return httpd_resp_sendstr(r, "{\"error\":\"api_token required\"}");
}

static esp_err_t send_json(httpd_req_t *r, const char *s)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, s);
}

static bool query(httpd_req_t *r, const char *key, char *out, size_t cap)
{
    char q[384];
    out[0] = 0;
    return httpd_req_get_url_query_str(r, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, key, out, cap) == ESP_OK;
}

// "2026-12-14.txt" or "2026-12-14/094107.wav": letters, digits, '.', '-', '_', at most one '/'
static bool safe_name(const char *n)
{
    if (!n[0] || strstr(n, "..") || n[0] == '/' || n[0] == '.') return false;
    int slashes = 0;
    for (const char *c = n; *c; c++) {
        if (*c == '/') {
            slashes++;
        } else if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '.' ||
                     *c == '-' || *c == '_')) {
            return false;
        }
    }
    return slashes <= 1;
}

static esp_err_t h_status(httpd_req_t *r)
{
    if (!authorized(r)) return deny(r);
    scribe_stats_t st = {0};
    if (g_scribe) scribe_stats(g_scribe, &st);
    uint64_t total = 0, freeb = 0;
    sd_usage(&total, &freeb);
    struct timeval tv;
    gettimeofday(&tv, NULL);
    static char esc[sizeof(st.last_line) * 2], out[3072];
    json_esc(st.last_line, esc, sizeof(esc));
    char dev[80], tz[140], model[200];
    json_esc(g_cfg.device, dev, sizeof(dev));
    json_esc(g_cfg.tz, tz, sizeof(tz));
    json_esc(g_model_desc, model, sizeof(model));
    snprintf(out, sizeof(out),
             "{\"app\":\"babytalk-scribe\",\"version\":\"" SCRIBE_VERSION "\",\"device\":\"%s\","
             "\"time_ms\":%lld,\"clock_ok\":%s,\"tz\":\"%s\",\"uptime_s\":%lld,"
             "\"ip\":\"%s\",\"network\":\"%s\",\"model\":\"%s\",\"listening\":%s,"
             "\"sd\":{\"ok\":%s,\"total_mb\":%llu,\"free_mb\":%llu},\"keep_audio\":%d,"
             "\"stretches\":%u,\"lines\":%u,\"empty\":%u,\"skipped\":%u,\"write_errors\":%u,\"queued\":%u,"
             "\"level_db\":%.1f,\"floor_db\":%.1f,\"in_speech\":%s,\"last_ms\":%.0f,\"last_audio_ms\":%.0f,"
             "\"last_line\":\"%s\",\"internal_free\":%u,\"psram_free\":%u}",
             dev, (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000, net_clock_ok() ? "true" : "false", tz,
             (long long)(esp_timer_get_time() / 1000000), net_ip(), net_mode(), model, g_scribe ? "true" : "false",
             sd_ok() ? "true" : "false", (unsigned long long)(total >> 20), (unsigned long long)(freeb >> 20),
             g_cfg.keep_audio, (unsigned)st.stretches, (unsigned)st.lines, (unsigned)st.empty, (unsigned)st.skipped,
             (unsigned)st.write_errors, (unsigned)st.queued, st.level_db, st.floor_db, st.in_speech ? "true" : "false",
             st.last_ms, st.last_audio_ms, esc, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return send_json(r, out);
}

static esp_err_t h_files(httpd_req_t *r)
{
    if (!authorized(r)) return deny(r);
    char sub[32], path[160];
    bool in_day = query(r, "dir", sub, sizeof(sub)) && sub[0];
    if (in_day && (!safe_name(sub) || strchr(sub, '/'))) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "bad dir");
    snprintf(path, sizeof(path), "%s%s%s", TRANSCRIPT_DIR, in_day ? "/" : "", in_day ? sub : "");
    httpd_resp_set_type(r, "application/json");
    httpd_resp_sendstr_chunk(r, "[");
    DIR *d = opendir(path);
    bool first = true;
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            const char *n = e->d_name;
            size_t len = strlen(n);
            bool want = in_day ? (len > 4 && !strcasecmp(n + len - 4, ".wav")) : (len > 4 && !strcasecmp(n + len - 4, ".txt"));
            bool is_dir = !in_day && e->d_type == DT_DIR && n[0] != '.';
            if (!want && !is_dir) continue;
            char fp[300], item[160];
            struct stat sb = {0};
            snprintf(fp, sizeof(fp), "%s/%s", path, n);
            stat(fp, &sb);
            snprintf(item, sizeof(item), "%s{\"name\":\"%s\",\"size\":%ld%s}", first ? "" : ",", n, (long)sb.st_size,
                     is_dir ? ",\"dir\":true" : "");
            httpd_resp_sendstr_chunk(r, item);
            first = false;
        }
        closedir(d);
    }
    httpd_resp_sendstr_chunk(r, "]");
    return httpd_resp_sendstr_chunk(r, NULL);
}

static esp_err_t h_file(httpd_req_t *r)
{
    if (!authorized(r)) return deny(r);
    char name[64], off[24], path[160];
    if (!query(r, "name", name, sizeof(name)) || !safe_name(name))
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "bad name");
    long offset = query(r, "offset", off, sizeof(off)) ? atol(off) : 0;
    snprintf(path, sizeof(path), "%s/%s", TRANSCRIPT_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "no such file");
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (offset < 0 || offset > size) offset = size;
    fseek(f, offset, SEEK_SET);
    size_t len = strlen(name);
    httpd_resp_set_type(r, len > 4 && !strcasecmp(name + len - 4, ".wav") ? "audio/wav" : "text/plain; charset=utf-8");
    char sz[24];
    snprintf(sz, sizeof(sz), "%ld", size);
    httpd_resp_set_hdr(r, "X-File-Size", sz);  // the whole file's size, whatever the offset
    char *buf = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    esp_err_t rc = ESP_OK;
    size_t n;
    while (buf && (n = fread(buf, 1, 8192, f)) > 0) {
        if ((rc = httpd_resp_send_chunk(r, buf, (ssize_t)n)) != ESP_OK) break;
    }
    heap_caps_free(buf);
    fclose(f);
    if (rc == ESP_OK) rc = httpd_resp_send_chunk(r, NULL, 0);
    return rc;
}

static esp_err_t h_live(httpd_req_t *r)
{
    if (!authorized(r)) return deny(r);
    char a[16];
    uint32_t after = query(r, "after", a, sizeof(a)) ? (uint32_t)strtoul(a, NULL, 10) : 0;
    static char lines[16384], out[16448];
    uint32_t seq = live_json(after, lines, sizeof(lines));
    snprintf(out, sizeof(out), "{\"seq\":%u,\"lines\":%s}", (unsigned)seq, lines);
    return send_json(r, out);
}

static int read_body(httpd_req_t *r, char *buf, size_t cap)
{
    if (r->content_len >= cap) return -1;
    size_t got = 0;
    while (got < r->content_len) {
        int k = httpd_req_recv(r, buf + got, r->content_len - got);
        if (k <= 0) return -1;
        got += (size_t)k;
    }
    buf[got] = 0;
    return (int)got;
}

static esp_err_t h_time(httpd_req_t *r)
{
    if (!authorized(r)) return deny(r);
    char body[256], v[96];
    if (read_body(r, body, sizeof(body)) < 0) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "body");
    if (httpd_query_key_value(body, "tz", v, sizeof(v)) == ESP_OK && v[0]) {
        // form-encoded: '+' and %2C from the app's encoder
        char dec[96];
        size_t w = 0;
        for (const char *c = v; *c && w < sizeof(dec) - 1; c++) {
            if (*c == '%' && c[1] && c[2]) {
                char hx[3] = {c[1], c[2], 0};
                dec[w++] = (char)strtol(hx, NULL, 16);
                c += 2;
            } else {
                dec[w++] = *c == '+' ? ' ' : *c;
            }
        }
        dec[w] = 0;
        if (strcmp(dec, g_cfg.tz) && !cfg_set(&g_cfg, "tz", dec)) {
            net_apply_tz();
            sd_save_cfg();
        }
    }
    if (httpd_query_key_value(body, "epoch_ms", v, sizeof(v)) == ESP_OK) {
        long long ms = atoll(v);
        if (ms < SCRIBE_EPOCH_MIN_MS) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "epoch_ms");
        struct timeval tv = {.tv_sec = (time_t)(ms / 1000), .tv_usec = (suseconds_t)(ms % 1000) * 1000};
        settimeofday(&tv, NULL);
        ESP_LOGI(TAG, "clock set by the app");
    }
    return send_json(r, "{\"ok\":true}");
}

static void restart_later(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

static esp_err_t h_config(httpd_req_t *r)
{
    if (!authorized(r)) return deny(r);
    static char body[2048];
    if (read_body(r, body, sizeof(body)) < 0) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "body");
    scribe_cfg_t c = g_cfg;
    int used = cfg_parse(&c, body);
    if (!c.api_token[0] || strlen(c.api_token) < 8)
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "api_token must be 8+ characters");
    g_cfg = c;
    if (g_scribe) scribe_set_keep_audio(g_scribe, g_cfg.keep_audio);
    net_apply_tz();
    int saved = sd_save_cfg();
    char out[96];
    snprintf(out, sizeof(out), "{\"keys\":%d,\"saved\":%s,\"restart_for\":\"wifi, model, mic, detection\"}", used,
             saved ? "false" : "true");
    return send_json(r, out);
}

static esp_err_t h_restart(httpd_req_t *r)
{
    if (!authorized(r)) return deny(r);
    send_json(r, "{\"ok\":true}");
    xTaskCreate(restart_later, "restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

// A small page for a browser: enter the token once, see the status, the files and the live lines.
static const char PAGE[] =
    "<!DOCTYPE html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width'>"
    "<title>BabyTalk Scribe</title><style>body{font:15px system-ui;margin:1em;max-width:50em}"
    "pre{white-space:pre-wrap;background:#f4f4f4;padding:.6em}a{margin-right:1em}</style></head><body>"
    "<h2>BabyTalk Scribe</h2><p><input id=t placeholder='api_token' size=24> <button onclick='go()'>Open</button></p>"
    "<div id=s></div><h3>Days</h3><div id=f></div><h3>Live</h3><pre id=l></pre><script>"
    "let T=localStorage.t||'',S=0;t.value=T;const H=()=>({headers:{Authorization:'Bearer '+T}});"
    "function go(){T=localStorage.t=t.value;load()}"
    "async function load(){let r=await fetch('/api/status',H());if(!r.ok){s.textContent='Wrong token';return}"
    "let j=await r.json();s.textContent=`${j.device}: ${j.listening?'listening':'not listening'}, clock ${j.clock_ok?'set':'NOT set'}, "
    "SD ${j.sd.ok?j.sd.free_mb+' MB free':'missing'}, ${j.lines} lines, model ${j.model}`;"
    "let fl=await (await fetch('/api/files',H())).json();f.innerHTML='';"
    "fl.filter(x=>!x.dir).sort((a,b)=>b.name<a.name?-1:1).forEach(x=>{let a=document.createElement('a');a.href='#';"
    "a.textContent=x.name;a.onclick=async()=>{let t=await (await fetch('/api/file?name='+x.name,H())).text();"
    "l.textContent=t};f.appendChild(a)});poll()}"
    "async function poll(){let j=await (await fetch('/api/live?after='+S,H())).json();S=j.seq;"
    "j.lines.forEach(x=>l.textContent+=x.line+'\\n');setTimeout(poll,3000)}if(T)load()</script></body></html>";

static esp_err_t h_page(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html");
    return httpd_resp_send(r, PAGE, sizeof(PAGE) - 1);
}

void web_start(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.stack_size = 6144;
    c.max_uri_handlers = 12;
    c.lru_purge_enable = true;
    c.core_id = 0;
    httpd_handle_t h;
    if (httpd_start(&h, &c) != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed");
        return;
    }
    const httpd_uri_t u[] = {
        {.uri = "/", .method = HTTP_GET, .handler = h_page},
        {.uri = "/api/status", .method = HTTP_GET, .handler = h_status},
        {.uri = "/api/files", .method = HTTP_GET, .handler = h_files},
        {.uri = "/api/file", .method = HTTP_GET, .handler = h_file},
        {.uri = "/api/live", .method = HTTP_GET, .handler = h_live},
        {.uri = "/api/time", .method = HTTP_POST, .handler = h_time},
        {.uri = "/api/config", .method = HTTP_POST, .handler = h_config},
        {.uri = "/api/restart", .method = HTTP_POST, .handler = h_restart},
    };
    for (size_t i = 0; i < sizeof(u) / sizeof(u[0]); i++) httpd_register_uri_handler(h, &u[i]);
}
