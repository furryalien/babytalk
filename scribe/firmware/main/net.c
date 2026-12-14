// Wi-Fi, the clock and the board's name on the network.
//
// With wifi_ssid set the board joins that network, sets its clock by NTP and answers as
// <device>.local. With no network configured, or none reachable within 20 s, it also opens
// its own access point "<device>-scribe" (WPA2, the password is the api_token) at
// 192.168.4.1, so the phone app can still set its clock and collect the transcripts; it
// keeps trying the home network meanwhile.
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "app.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"
#include "tfile.h"

static const char *TAG = "net";
static char s_ip[16];
static esp_netif_t *s_sta, *s_ap;
static volatile bool s_got_ip, s_ap_on;
static char s_host[33];

void net_apply_tz(void)
{
    setenv("TZ", g_cfg.tz[0] ? g_cfg.tz : "UTC0", 1);
    tzset();
}

bool net_clock_ok(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 >= SCRIBE_EPOCH_MIN_MS;
}

const char *net_ip(void) { return s_ip; }

const char *net_mode(void)
{
    if (s_got_ip && s_ap_on) return "station + access point";
    if (s_got_ip) return "station";
    if (s_ap_on) return "access point";
    return "off";
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (g_cfg.wifi_ssid[0]) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_got_ip = false;
        if (!s_ap_on) s_ip[0] = 0;
        if (g_cfg.wifi_ssid[0]) esp_wifi_connect();  // the driver paces its own retries
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_got_ip = true;
        ESP_LOGI(TAG, "on %s as %s (http://%s.local/)", g_cfg.wifi_ssid, s_ip, s_host);
    }
}

static void start_ap(void)
{
    if (s_ap_on) return;
    wifi_config_t ap = {0};
    snprintf((char *)ap.ap.ssid, sizeof(ap.ap.ssid), "%s-scribe", s_host);
    ap.ap.ssid_len = (uint8_t)strlen((char *)ap.ap.ssid);
    snprintf((char *)ap.ap.password, sizeof(ap.ap.password), "%s", g_cfg.api_token);
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 2;
    ap.ap.channel = 6;
    if (strlen(g_cfg.api_token) < 8) {
        ESP_LOGW(TAG, "api_token shorter than 8 characters: no access point");
        return;
    }
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK) return;
    s_ap_on = true;
    if (!s_got_ip) snprintf(s_ip, sizeof(s_ip), "192.168.4.1");
    ESP_LOGI(TAG, "access point \"%s\" (password: the api_token) at http://192.168.4.1/", ap.ap.ssid);
}

static void ap_watch(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(20000));
    if (!s_got_ip) start_ap();
    vTaskDelete(NULL);
}

void net_start(void)
{
    // the network name: letters, digits and '-' from the device name
    size_t k = 0;
    for (const char *c = g_cfg.device; *c && k < sizeof(s_host) - 1; c++)
        s_host[k++] = isalnum((unsigned char)*c) ? (char)tolower((unsigned char)*c) : '-';
    s_host[k] = 0;
    if (!k) snprintf(s_host, sizeof(s_host), "scribe");

    esp_netif_init();
    esp_event_loop_create_default();
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, s_host);
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t e = esp_wifi_init(&wc);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(e));
        return;
    }
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    wifi_config_t sta = {0};
    snprintf((char *)sta.sta.ssid, sizeof(sta.sta.ssid), "%s", g_cfg.wifi_ssid);
    snprintf((char *)sta.sta.password, sizeof(sta.sta.password), "%s", g_cfg.wifi_pass);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &sta);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);  // listening all day: let the radio doze
    if (!g_cfg.wifi_ssid[0]) start_ap();
    esp_wifi_start();
    if (g_cfg.wifi_ssid[0]) xTaskCreate(ap_watch, "ap_watch", 2560, NULL, 2, NULL);

    static esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sc.servers[0] = g_cfg.ntp[0] ? g_cfg.ntp : "pool.ntp.org";
    esp_netif_sntp_init(&sc);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(s_host);
        mdns_instance_name_set("BabyTalk Scribe");
        mdns_txt_item_t txt[] = {{"app", "babytalk-scribe"}, {"version", SCRIBE_VERSION}};
        mdns_service_add(NULL, "_babytalk-scribe", "_tcp", 80, txt, 2);
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
}
