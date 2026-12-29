#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "global_state.h"
#include "nvs_config.h"
#include "utils.h"

#include "lottup_netwatch.h"
#include "lottup_achievements.h"
#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_events.h"
#include "lottup_history.h"
#include "lottup_watchdog.h"
#include "lottup_summary.h"
#include "lottup_quiet.h"
#include "lottup_payout.h"
#include "lottup_health.h"
#include "lottup_pools.h"
#include "lottup_telegram.h"

static const char * TAG = "lottup_alerts";

#define KEY_NTFY        "al_ntfy"
#define KEY_TG_TOKEN    "al_tg_token"
#define KEY_TG_CHAT     "al_tg_chat"
#define KEY_LANGUAGE    "al_lang"       // "pt" or anything else for English
#define KEY_ON_BLOCK    "al_block"
#define KEY_ON_BEST     "al_best"
#define KEY_SHARE_DIFF  "al_share_diff"
#define KEY_ON_HOT      "al_hot"
#define KEY_ON_POOL     "al_pool"
#define KEY_ON_PAYOUT   "al_payout"
#define KEY_ON_TUNE     "al_tune"
#define KEY_ON_BOOT     "al_boot"       // a message when it runs again after a restart
#define KEY_POOL_HASH   "al_pool_hash"
#define KEY_NEAR        "al_near"       // near miss: a share above 1/N of a block, 0 = off
#define KEY_NEAR_DIFF   "nm_diff"       // closest call so far
#define KEY_NEAR_TIME   "nm_time"
#define DEFAULT_NEAR    100000

#define MASKED "*****"
#define POOL_DOWN_AFTER_S   120
#define SHARE_ALERT_GAP_S   60

typedef struct {
    lottup_alert_priority_t priority;
    char title[64];
    char body[400];
} alert_t;

static GlobalState * GLOBAL_STATE;
static QueueHandle_t queue;

static volatile double pending_share_diff;
static int64_t last_share_alert_us;

// ---------------------------------------------------------------------------
// Sending
// ---------------------------------------------------------------------------

static esp_err_t http_post(const char * url, const char * content_type, const char * body,
                           const char * const * headers, int header_count)
{
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return ESP_FAIL;

    esp_http_client_set_header(client, "Content-Type", content_type);
    for (int i = 0; i + 1 < header_count * 2; i += 2) {
        esp_http_client_set_header(client, headers[i], headers[i + 1]);
    }
    esp_http_client_set_post_field(client, body, strlen(body));

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err == ESP_OK && (status < 200 || status >= 300)) {
        ESP_LOGW(TAG, "%s answered HTTP %d", url, status);
        return ESP_FAIL;
    }
    return err;
}

static bool send_ntfy(const alert_t * a)
{
    char url[160];
    if (!lottup_config_get_str(KEY_NTFY, url, sizeof(url), NULL) || !url[0]) return false;

    const char * priority = a->priority == LOTTUP_ALERT_URGENT ? "5" : a->priority == LOTTUP_ALERT_HIGH ? "4" : "3";
    const char * tags = a->priority == LOTTUP_ALERT_URGENT ? "tada" : "pick";
    const char * headers[] = { "Title", a->title, "Priority", priority, "Tags", tags };

    esp_err_t err = http_post(url, "text/plain", a->body, headers, 3);
    if (err != ESP_OK) ESP_LOGW(TAG, "ntfy alert failed: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

bool lottup_alerts_telegram_call(const char * method, const char * json)
{
    char token[96], url[176];
    if (!lottup_config_get_str(KEY_TG_TOKEN, token, sizeof(token), NULL) || !token[0]) return false;
    snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/%s", token, method);
    return http_post(url, "application/json", json, NULL, 0) == ESP_OK;
}

bool lottup_alerts_telegram_text(const char * text)
{
    char chat[32];
    if (!lottup_config_get_str(KEY_TG_CHAT, chat, sizeof(chat), NULL) || !chat[0]) return false;

    cJSON * json = cJSON_CreateObject();
    if (!json) return false;
    cJSON_AddStringToObject(json, "chat_id", chat);
    cJSON_AddStringToObject(json, "text", text);
    char * body = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!body) return false;

    bool sent = lottup_alerts_telegram_call("sendMessage", body);
    free(body);
    if (!sent) ESP_LOGW(TAG, "Telegram message failed");
    return sent;
}

static bool send_telegram(const alert_t * a)
{
    char text[sizeof(a->title) + sizeof(a->body) + 2];
    snprintf(text, sizeof(text), "%s\n%s", a->title, a->body);
    return lottup_alerts_telegram_text(text);
}

static void sender_task(void * arg)
{
    alert_t a;
    while (1) {
        if (xQueueReceive(queue, &a, portMAX_DELAY) != pdTRUE) continue;
        if (!GLOBAL_STATE->SYSTEM_MODULE.is_connected) {
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
        ESP_LOGI(TAG, "Sending alert: %s", a.title);
        send_ntfy(&a);
        send_telegram(&a);
    }
}

void lottup_alerts_send(lottup_alert_priority_t priority, const char * title, const char * body)
{
    if (!queue) return;
    alert_t a = { .priority = priority };
    char hostname[32];
    strlcpy(hostname, GLOBAL_STATE->SYSTEM_MODULE.mdns_hostname[0] ? GLOBAL_STATE->SYSTEM_MODULE.mdns_hostname : "bitaxe", sizeof(hostname));
    snprintf(a.title, sizeof(a.title), "%s: %s", hostname, title);
    strlcpy(a.body, body, sizeof(a.body));
    if (xQueueSend(queue, &a, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Alert queue full, dropping: %s", title);
    }
}

bool lottup_alerts_test(void)
{
    char buf[160];
    bool ntfy = lottup_config_get_str(KEY_NTFY, buf, sizeof(buf), NULL) && buf[0];
    bool tg = lottup_config_get_str(KEY_TG_TOKEN, buf, sizeof(buf), NULL) && buf[0];
    if (!ntfy && !tg) return false;
    lottup_alerts_send(LOTTUP_ALERT_INFO, "Test alert", "Alerts from Lottup AxeOS are working.");
    return true;
}

// ---------------------------------------------------------------------------
// Watching for events
// ---------------------------------------------------------------------------

void lottup_alerts_on_share(double diff)
{
    lottup_summary_on_share(diff);
    if (diff > pending_share_diff) pending_share_diff = diff;
}

static uint32_t pool_settings_hash(char * primary_user, size_t len)
{
    uint32_t h = 5381;
    primary_user[0] = '\0';
    for (int i = 0; i < MAX_POOLS; i++) {
        char * json = nvs_config_get_string_indexed(NVS_CONFIG_POOL, i);
        if (!json) continue;
        for (const char * p = json; *p; p++) h = h * 33 + (uint8_t) *p;
        if (i == GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index) {
            cJSON * root = cJSON_Parse(json);
            cJSON * user = root ? cJSON_GetObjectItem(root, "stratumUser") : NULL;
            if (cJSON_IsString(user)) strlcpy(primary_user, user->valuestring, len);
            cJSON_Delete(root);
        }
        free(json);
    }
    return h;
}

static void format_diff(double diff, char * buf, size_t len)
{
    suffixString((uint64_t) diff, buf, len, 0);
}

#define L(english, portuguese) (lottup_alerts_portuguese() ? (portuguese) : (english))

// "Back up" once the miner is online again: why it restarted, how long it was
// off when that was more than a restart takes, and the version it runs.
static void send_back_up(void)
{
    const char * why;
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:  why = L("the power came back on", "a energia voltou"); break;
        case ESP_RST_SW:       why = L("it was restarted", "foi reiniciado"); break;
        case ESP_RST_PANIC:    why = L("it crashed and restarted itself", "falhou e reiniciou sozinho"); break;
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:      why = L("it hung and restarted itself", "bloqueou e reiniciou sozinho"); break;
        case ESP_RST_BROWNOUT: why = L("the power dipped", "a energia baixou demasiado"); break;
        default:               why = L("it was reset", "foi reposto"); break;
    }

    char off[64] = "";
    time_t now = time(NULL), last = lottup_history_on_until();
    if (now > 1600000000 && last && now - last >= 31 * 60) {
        long minutes = (long) (now - last) / 60;
        if (minutes >= 2 * 1440) snprintf(off, sizeof(off), L("\n⏱ Off for about %ld days", "\n⏱ Desligado cerca de %ld dias"), minutes / 1440);
        else if (minutes >= 120) snprintf(off, sizeof(off), L("\n⏱ Off for about %ld hours", "\n⏱ Desligado cerca de %ld horas"), minutes / 60);
        else snprintf(off, sizeof(off), L("\n⏱ Off for about %ld minutes", "\n⏱ Desligado cerca de %ld minutos"), minutes);
    }

    char msg[224];
    snprintf(msg, sizeof(msg), L("✅ Running again: %s%s\n📦 Version %s", "✅ A funcionar outra vez: %s%s\n📦 Versão %s"),
             why, off, esp_app_get_description()->version);
    lottup_alerts_send(LOTTUP_ALERT_INFO, L("Back up", "De volta"), msg);
}

static void monitor_task(void * arg)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;

    int last_blocks = sys->block_found;
    uint64_t last_best = sys->best_nonce_diff;
    bool last_overheat = sys->overheat_mode;
    int64_t pool_down_since = 0;
    bool pool_down_alerted = false;

    char user[96];
    uint32_t stored_hash = lottup_config_get_u16(KEY_POOL_HASH, 0);
    uint32_t hash = pool_settings_hash(user, sizeof(user)) & 0xFFFF;
    if (stored_hash != hash) lottup_config_set_u16(KEY_POOL_HASH, hash);
    int minute = 0;
    bool back_up_sent = false;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        int64_t now = esp_timer_get_time();

        // Wait for the clock (to say how long it was off), but not forever
        if (!back_up_sent && sys->is_connected && (time(NULL) > 1600000000 || now > 120 * 1000000LL)) {
            back_up_sent = true;
            if (lottup_config_get_bool(KEY_ON_BOOT, true)) send_back_up();
        }
        char msg[192], d1[16], d2[16];

        lottup_watchdog_tick(now);
        lottup_summary_tick();
        lottup_quiet_tick(now);
        lottup_payout_tick(now);
        lottup_health_tick(now);
        lottup_netwatch_tick(now);
        lottup_events_tick(now);
        lottup_achievements_tick();

        if (sys->block_found > last_blocks) {
            last_blocks = sys->block_found;
            if (lottup_config_get_bool(KEY_ON_BLOCK, true)) {
                snprintf(msg, sizeof(msg), "Your miner found a Bitcoin block! Blocks found: %d. Check your pool and wallet.", last_blocks);
                lottup_alerts_send(LOTTUP_ALERT_URGENT, "BLOCK FOUND!", msg);
            }
        }

        if (sys->best_nonce_diff > last_best) {
            if (last_best > 0 && lottup_config_get_bool(KEY_ON_BEST, true)) {
                format_diff(sys->best_nonce_diff, d1, sizeof(d1));
                format_diff(GLOBAL_STATE->network_nonce_diff, d2, sizeof(d2));
                snprintf(msg, sizeof(msg), "New best share ever: %s (a block needs %s).", d1, d2);
                lottup_alerts_send(LOTTUP_ALERT_HIGH, "New best share", msg);
            }
            last_best = sys->best_nonce_diff;
        }

        double share = pending_share_diff;
        pending_share_diff = 0;
        float threshold = lottup_config_get_float(KEY_SHARE_DIFF, 0);
        // Near miss: a share within 1/N of a whole block
        float near = lottup_config_get_float(KEY_NEAR, DEFAULT_NEAR);
        double network = (double) GLOBAL_STATE->network_nonce_diff;
        if (near > 0 && network > 0 && share >= network / near) {
            float closest = lottup_config_get_float(KEY_NEAR_DIFF, 0);
            if (share > closest) {
                char when[16];
                snprintf(when, sizeof(when), "%lu", (unsigned long) time(NULL));
                lottup_config_set_float(KEY_NEAR_DIFF, (float) share);
                lottup_config_set_str(KEY_NEAR_TIME, when);
            }
            format_diff(share, d1, sizeof(d1));
            format_diff(network, d2, sizeof(d2));
            snprintf(msg, sizeof(msg), "So close! A share of %s, that's 1/%.0f of a block (%s). %s",
                     d1, network / share, d2, share > closest ? "Your closest call yet." : "");
            lottup_alerts_send(LOTTUP_ALERT_URGENT, "Near miss", msg);
            last_share_alert_us = now;   // don't also send a "big share" for it
        }

        if (threshold > 0 && share >= threshold && now - last_share_alert_us > (int64_t) SHARE_ALERT_GAP_S * 1000000) {
            last_share_alert_us = now;
            format_diff(share, d1, sizeof(d1));
            format_diff(threshold, d2, sizeof(d2));
            snprintf(msg, sizeof(msg), "Found a share of %s (your alert is set at %s).", d1, d2);
            lottup_alerts_send(LOTTUP_ALERT_HIGH, "Big share", msg);
        }

        if (sys->overheat_mode && !last_overheat && lottup_config_get_bool(KEY_ON_HOT, true)) {
            lottup_alerts_send(LOTTUP_ALERT_URGENT, "Overheating",
                               "The miner overheated and went into safe mode. It will restart at reduced settings once it cools down. Check the fan and airflow.");
        }
        last_overheat = sys->overheat_mode;

        if (sys->pools_unavailable) {
            if (!pool_down_since) pool_down_since = now;
            if (!pool_down_alerted && now - pool_down_since > (int64_t) POOL_DOWN_AFTER_S * 1000000) {
                pool_down_alerted = true;
                if (lottup_config_get_bool(KEY_ON_POOL, true)) {
                    lottup_alerts_send(LOTTUP_ALERT_HIGH, "Pool unreachable",
                                       "The miner can't reach any of its pools and has stopped mining.");
                }
            }
        } else {
            if (pool_down_alerted && lottup_config_get_bool(KEY_ON_POOL, true)) {
                lottup_alerts_send(LOTTUP_ALERT_INFO, "Pool back", "The miner is connected to a pool again and mining.");
            }
            pool_down_since = 0;
            pool_down_alerted = false;
        }

        // Payout settings: check once a minute.
        if (++minute >= 12) {
            minute = 0;
            uint32_t h = pool_settings_hash(user, sizeof(user)) & 0xFFFF;
            if (h != hash) {
                hash = h;
                lottup_config_set_u16(KEY_POOL_HASH, h);
                if (lottup_config_get_bool(KEY_ON_PAYOUT, true)) {
                    snprintf(msg, sizeof(msg), "Pool settings were changed. Primary pool user is now: %.120s. If this wasn't you, check your miner.", user);
                    lottup_alerts_send(LOTTUP_ALERT_URGENT, "Payout settings changed", msg);
                }
            }
        }
    }
}

void lottup_alerts_start(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    lottup_watchdog_init(global_state);
    lottup_summary_init(global_state);
    lottup_quiet_init(global_state);
    lottup_payout_init(global_state);
    lottup_health_init(global_state);
    lottup_netwatch_init(global_state);
    lottup_events_init(global_state);
    lottup_achievements_init(global_state);
    lottup_pools_init(global_state);
    lottup_telegram_start(global_state);
    queue = xQueueCreate(8, sizeof(alert_t));
    if (!queue) return;
    // Internal RAM stack: this task reads/writes flash (NVS, SPIFFS), which
    // is not allowed from a task whose stack lives in PSRAM.
    if (xTaskCreate(sender_task, "lottup alerts", 8192, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Error creating alert sender task");
    }
    // Internal RAM stack: this task reads/writes flash (NVS, SPIFFS), which
    // is not allowed from a task whose stack lives in PSRAM.
    if (xTaskCreate(monitor_task, "lottup watch", 6144, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Error creating alert monitor task");
    }
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

void lottup_alerts_settings_json(cJSON * root)
{
    char buf[160];
    cJSON * a = cJSON_AddObjectToObject(root, "alerts");
    lottup_config_get_str(KEY_NTFY, buf, sizeof(buf), "");
    cJSON_AddStringToObject(a, "ntfyUrl", buf);
    bool has_token = lottup_config_get_str(KEY_TG_TOKEN, buf, sizeof(buf), NULL) && buf[0];
    cJSON_AddStringToObject(a, "telegramToken", has_token ? MASKED : "");
    lottup_config_get_str(KEY_TG_CHAT, buf, sizeof(buf), "");
    cJSON_AddStringToObject(a, "telegramChatId", buf);
    lottup_config_get_str(KEY_LANGUAGE, buf, sizeof(buf), "en");
    cJSON_AddStringToObject(a, "language", strcmp(buf, "pt") == 0 ? "pt" : "en");
    cJSON_AddBoolToObject(a, "telegramCommands", lottup_config_get_bool(LOTTUP_KEY_TG_COMMANDS, false));
    lottup_config_get_str(LOTTUP_KEY_TG_ALLOWED, buf, sizeof(buf), "");
    cJSON_AddStringToObject(a, "telegramAllowed", buf);
    cJSON_AddBoolToObject(a, "onBlock", lottup_config_get_bool(KEY_ON_BLOCK, true));
    cJSON_AddBoolToObject(a, "onBestShare", lottup_config_get_bool(KEY_ON_BEST, true));
    cJSON_AddNumberToObject(a, "shareDiff", lottup_config_get_float(KEY_SHARE_DIFF, 0));
    cJSON_AddBoolToObject(a, "onOverheat", lottup_config_get_bool(KEY_ON_HOT, true));
    cJSON_AddBoolToObject(a, "onPoolDown", lottup_config_get_bool(KEY_ON_POOL, true));
    cJSON_AddBoolToObject(a, "onPayoutChange", lottup_config_get_bool(KEY_ON_PAYOUT, true));
    cJSON_AddBoolToObject(a, "onRestart", lottup_config_get_bool(KEY_ON_BOOT, true));
    cJSON_AddBoolToObject(a, "onAutotune", lottup_config_get_bool(KEY_ON_TUNE, true));
    cJSON_AddNumberToObject(a, "nearMiss", lottup_config_get_float(KEY_NEAR, DEFAULT_NEAR));

    char when[16];
    float closest = lottup_config_get_float(KEY_NEAR_DIFF, 0);
    lottup_config_get_str(KEY_NEAR_TIME, when, sizeof(when), "0");
    cJSON * c = cJSON_AddObjectToObject(root, "closestCall");
    cJSON_AddNumberToObject(c, "difficulty", closest);
    cJSON_AddNumberToObject(c, "time", (double) strtoul(when, NULL, 10));
}

static void apply_str(cJSON * obj, const char * name, const char * key, size_t max)
{
    cJSON * item = cJSON_GetObjectItem(obj, name);
    if (!cJSON_IsString(item) || strcmp(item->valuestring, MASKED) == 0) return;
    if (strlen(item->valuestring) >= max) return;
    lottup_config_set_str(key, item->valuestring);
}

static void apply_bool(cJSON * obj, const char * name, const char * key)
{
    cJSON * item = cJSON_GetObjectItem(obj, name);
    if (cJSON_IsBool(item)) lottup_config_set_bool(key, cJSON_IsTrue(item));
}

void lottup_alerts_apply_json(cJSON * root)
{
    cJSON * a = cJSON_GetObjectItem(root, "alerts");
    if (!cJSON_IsObject(a)) return;
    apply_str(a, "ntfyUrl", KEY_NTFY, 160);
    apply_str(a, "telegramToken", KEY_TG_TOKEN, 96);
    apply_str(a, "telegramChatId", KEY_TG_CHAT, 32);
    apply_bool(a, "telegramCommands", LOTTUP_KEY_TG_COMMANDS);
    cJSON * allowed = cJSON_GetObjectItem(a, "telegramAllowed");
    if (cJSON_IsString(allowed) && strspn(allowed->valuestring, "0123456789, ") == strlen(allowed->valuestring)) {
        apply_str(a, "telegramAllowed", LOTTUP_KEY_TG_ALLOWED, 160);
    }
    cJSON * language = cJSON_GetObjectItem(a, "language");
    if (cJSON_IsString(language)) lottup_config_set_str(KEY_LANGUAGE, strcmp(language->valuestring, "pt") == 0 ? "pt" : "en");
    apply_bool(a, "onBlock", KEY_ON_BLOCK);
    apply_bool(a, "onBestShare", KEY_ON_BEST);
    apply_bool(a, "onOverheat", KEY_ON_HOT);
    apply_bool(a, "onPoolDown", KEY_ON_POOL);
    apply_bool(a, "onPayoutChange", KEY_ON_PAYOUT);
    apply_bool(a, "onAutotune", KEY_ON_TUNE);
    apply_bool(a, "onRestart", KEY_ON_BOOT);
    cJSON * near = cJSON_GetObjectItem(a, "nearMiss");
    if (cJSON_IsNumber(near) && near->valuedouble >= 0 && near->valuedouble <= 1e9) lottup_config_set_float(KEY_NEAR, (float) near->valuedouble);
    cJSON * diff = cJSON_GetObjectItem(a, "shareDiff");
    if (cJSON_IsNumber(diff) && diff->valuedouble >= 0) lottup_config_set_float(KEY_SHARE_DIFF, (float) diff->valuedouble);
}

void lottup_alerts_get_telegram_token(char * buf, size_t len)
{
    lottup_config_get_str(KEY_TG_TOKEN, buf, len, "");
}

bool lottup_alerts_portuguese(void)
{
    char language[4];
    lottup_config_get_str(KEY_LANGUAGE, language, sizeof(language), "en");
    return strcmp(language, "pt") == 0;
}

void lottup_alerts_get_telegram_chat(char * buf, size_t len)
{
    lottup_config_get_str(KEY_TG_CHAT, buf, len, "");
}

bool lottup_alerts_autotune_enabled(void)
{
    return lottup_config_get_bool(KEY_ON_TUNE, true);
}
