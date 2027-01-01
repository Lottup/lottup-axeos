#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "global_state.h"
#include "nvs_config.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_peers.h"

static const char * TAG = "lottup_peers";

#define KEY_ON        "pr_on"
#define KEY_LIST      "pr_list"      // "192.168.1.42,192.168.1.211"

#define POLL_S        120
#define FIRST_POLL_S  180            // let the others start too after a power cut
#define RETRY_S       60
#define TIMEOUT_MS    4000
#define MISSES        3              // in a row, so about six minutes
#define LIST_LEN      ((LOTTUP_PEERS_MAX + 1) * 16)   // the page sends this miner's own address too

typedef struct {
    char address[16];
    char name[32];
    float hashrate;          // GH/s when last seen
    int64_t seen_us;         // 0: not seen since this miner started
    uint8_t misses;
    bool alerted;            // this miner said it was offline
} peer_t;

static GlobalState * GLOBAL_STATE;
static peer_t peers[LOTTUP_PEERS_MAX];
static int peer_count;
static volatile bool busy;
static volatile bool reload = true;
static int64_t next_poll_us;

uint32_t lottup_peers_address(const char * text)
{
    unsigned a, b, c, d;
    char rest;
    if (!text || sscanf(text, "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &rest) != 4) return 0;
    if (a > 255 || b > 255 || c > 255 || d > 255) return 0;
    return (uint32_t) a << 24 | b << 16 | c << 8 | d;
}

bool lottup_peers_is_notifier(uint32_t own, const uint32_t * reachable, int count)
{
    for (int i = 0; i < count; i++) {
        if (reachable[i] && reachable[i] < own) return false;
    }
    return true;
}

void lottup_peers_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    next_poll_us = (int64_t) FIRST_POLL_S * 1000000;
}

// Reads the saved list, keeping what is known about miners that stay on it.
static void load(void)
{
    char list[LIST_LEN];
    lottup_config_get_str(KEY_LIST, list, sizeof(list), "");
    peer_t old[LOTTUP_PEERS_MAX];
    int old_count = peer_count;
    memcpy(old, peers, sizeof(old));
    memset(peers, 0, sizeof(peers));
    peer_count = 0;

    uint32_t own = lottup_peers_address(GLOBAL_STATE->SYSTEM_MODULE.ip_addr_str);
    char * save = NULL;
    for (char * item = strtok_r(list, ",", &save); item && peer_count < LOTTUP_PEERS_MAX; item = strtok_r(NULL, ",", &save)) {
        uint32_t address = lottup_peers_address(item);
        if (!address || address == own) continue;
        peer_t * p = &peers[peer_count++];
        strlcpy(p->address, item, sizeof(p->address));
        for (int i = 0; i < old_count; i++) {
            if (!strcmp(old[i].address, item)) *p = old[i];
        }
    }
}

// True when the miner answered at all. Older firmware has no ping page and says
// "not found", which still means it is alive.
static bool ask(peer_t * p)
{
    char url[64], body[256] = "";
    snprintf(url, sizeof(url), "http://%s/api/lottup/ping", p->address);
    esp_http_client_config_t config = { .url = url, .timeout_ms = TIMEOUT_MS };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;

    bool alive = false;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        alive = esp_http_client_fetch_headers(client) >= 0;
        if (alive && esp_http_client_get_status_code(client) == 200) {
            int len = esp_http_client_read_response(client, body, sizeof(body) - 1);
            if (len > 0) {
                body[len] = '\0';
                cJSON * json = cJSON_Parse(body);
                cJSON * name = cJSON_GetObjectItem(json, "name");
                cJSON * hashrate = cJSON_GetObjectItem(json, "hashRate");
                if (cJSON_IsString(name)) strlcpy(p->name, name->valuestring, sizeof(p->name));
                if (cJSON_IsNumber(hashrate)) p->hashrate = (float) hashrate->valuedouble;
                cJSON_Delete(json);
            }
        }
    }
    esp_http_client_cleanup(client);
    return alive;
}

static const char * label(const peer_t * p, char * buf, size_t len)
{
    if (p->name[0]) snprintf(buf, len, "%s (%s)", p->name, p->address);
    else snprintf(buf, len, "%s", p->address);
    return buf;
}

static void worker(void * arg)
{
    if (reload) {
        reload = false;
        load();
    }
    int64_t now = esp_timer_get_time();
    uint32_t reachable[LOTTUP_PEERS_MAX] = { 0 };
    bool gone[LOTTUP_PEERS_MAX] = { false };
    int gone_count = 0;
    char who[64], msg[256];

    for (int i = 0; i < peer_count; i++) {
        peer_t * p = &peers[i];
        if (ask(p)) {
            reachable[i] = lottup_peers_address(p->address);
            if (p->alerted) {
                snprintf(msg, sizeof(msg), "%s answers again, after about %d minutes.", label(p, who, sizeof(who)),
                         (int) ((now - p->seen_us) / 60000000));
                lottup_alerts_send(LOTTUP_ALERT_INFO, "Miner back online", msg);
            }
            p->misses = 0;
            p->alerted = false;
            p->seen_us = esp_timer_get_time();
        } else if (p->misses < 255 && ++p->misses == MISSES) {
            gone[i] = true;
            gone_count++;
        }
    }

    // Wi-Fi gone here: this miner is the one that is cut off, and can't send anything anyway.
    uint32_t own = lottup_peers_address(GLOBAL_STATE->SYSTEM_MODULE.ip_addr_str);
    if (gone_count && GLOBAL_STATE->SYSTEM_MODULE.is_connected && lottup_peers_is_notifier(own, reachable, peer_count)) {
        for (int i = 0; i < peer_count; i++) {
            peer_t * p = &peers[i];
            if (!gone[i]) continue;
            p->alerted = true;
            if (!p->seen_us) {
                p->seen_us = now;
                snprintf(msg, sizeof(msg), "%s has not answered since this miner started. It may be switched off, crashed or off the network.",
                         label(p, who, sizeof(who)));
            } else {
                snprintf(msg, sizeof(msg), "%s stopped answering about %d minutes ago. It may be switched off, crashed or off the network. It last reported %.0f GH/s.",
                         label(p, who, sizeof(who)), (int) ((now - p->seen_us) / 60000000), p->hashrate);
            }
            lottup_alerts_send(LOTTUP_ALERT_HIGH, "Miner offline", msg);
            ESP_LOGW(TAG, "%s", msg);
        }
    }
    busy = false;
    vTaskDelete(NULL);
}

void lottup_peers_tick(int64_t now_us)
{
    if (!GLOBAL_STATE || busy || now_us < next_poll_us) return;
    next_poll_us = now_us + (int64_t) POLL_S * 1000000;
    if (!lottup_config_get_bool(KEY_ON, true) || !GLOBAL_STATE->SYSTEM_MODULE.is_connected) return;

    busy = true;
    if (xTaskCreate(worker, "lottup peers", 6144, NULL, 3, NULL) != pdPASS) {
        busy = false;
        next_poll_us = now_us + (int64_t) RETRY_S * 1000000;
    }
}

cJSON * lottup_peers_ping_json(void)
{
    cJSON * root = cJSON_CreateObject();
    char * hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    cJSON_AddStringToObject(root, "name", hostname ? hostname : "");
    free(hostname);
    cJSON_AddNumberToObject(root, "hashRate", GLOBAL_STATE ? GLOBAL_STATE->SYSTEM_MODULE.hashrate_1m : 0);
    cJSON_AddNumberToObject(root, "paused", GLOBAL_STATE && GLOBAL_STATE->SYSTEM_MODULE.mining_paused ? 1 : 0);
    return root;
}

void lottup_peers_settings_json(cJSON * root)
{
    cJSON * p = cJSON_AddObjectToObject(root, "peers");
    cJSON_AddBoolToObject(p, "enabled", lottup_config_get_bool(KEY_ON, true));
    char list[LIST_LEN];
    lottup_config_get_str(KEY_LIST, list, sizeof(list), "");
    cJSON * items = cJSON_AddArrayToObject(p, "list");
    char * save = NULL;
    for (char * item = strtok_r(list, ",", &save); item; item = strtok_r(NULL, ",", &save)) {
        cJSON_AddItemToArray(items, cJSON_CreateString(item));
    }
}

bool lottup_peers_apply_json(cJSON * root)
{
    cJSON * p = cJSON_GetObjectItem(root, "peers");
    if (!cJSON_IsObject(p)) return true;

    cJSON * list = cJSON_GetObjectItem(p, "list");
    if (cJSON_IsArray(list)) {
        char saved[LIST_LEN] = "";
        int count = 0;
        cJSON * item;
        cJSON_ArrayForEach(item, list) {
            if (!cJSON_IsString(item) || !lottup_peers_address(item->valuestring)) return false;
            if (count++ > LOTTUP_PEERS_MAX) break;
            if (saved[0]) strlcat(saved, ",", sizeof(saved));
            strlcat(saved, item->valuestring, sizeof(saved));
        }
        char before[LIST_LEN];
        lottup_config_get_str(KEY_LIST, before, sizeof(before), "");
        if (strcmp(before, saved)) {
            lottup_config_set_str(KEY_LIST, saved);
            reload = true;
        }
    }
    cJSON * on = cJSON_GetObjectItem(p, "enabled");
    if (cJSON_IsBool(on)) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(on));
    return true;
}
