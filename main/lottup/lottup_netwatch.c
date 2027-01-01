#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "global_state.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_netwatch.h"
#include "lottup_update.h"

static const char * TAG = "lottup_netwatch";

#define KEY_ON          "nw_on"
#define KEY_SOLO        "nw_solo"     // alert on solo wins
#define KEY_DATES       "nw_dates"    // alert on difficulty changes and halving
#define KEY_LAST_HEIGHT "nw_last"     // highest block height already looked at
#define KEY_WIN         "nw_win"      // last solo win, as small JSON
#define KEY_NEXT_RET    "nw_next"     // retarget height of the current epoch
#define KEY_PRE_RET     "nw_pre"      // retarget height already announced a day before
#define KEY_HALVING     "nw_hv"       // "<halving height>:<milestone index>"

#define API             "https://mempool.space/api"
#define POLL_S          (20 * 60)
#define FIRST_POLL_S    90            // after boot, once Wi-Fi and the clock are up
#define RETRY_S         60            // couldn't start the task (memory is tight right after boot)
#define FAIL_RETRY_S    (5 * 60)      // mempool.space didn't answer
#define BLOCK_S         600
#define HALVING_EVERY   210000
#define DAY_BLOCKS      144

// mempool.space pool slugs of pools where the finder keeps the reward
static const char * SOLO_SLUGS[] = { "solock", "publicpool", "braiinssolo", "solopoolcom", "futurebitapollosolo" };

// Halving milestones, in blocks left: about 100, 30, 7 and 1 day(s)
static const int HALVING_MILESTONES[] = { 14400, 4320, 1008, 144 };
#define MILESTONE_COUNT (sizeof(HALVING_MILESTONES) / sizeof(HALVING_MILESTONES[0]))

static GlobalState * GLOBAL_STATE;
static volatile bool busy;
static int64_t next_poll_us;

// Last known network data (read by the web server, written by the worker)
static struct {
    bool known;
    time_t updated;
    uint32_t height;
    double diff_change;         // expected % at the next retarget
    double prev_change;         // % at the last retarget
    uint32_t remaining_blocks;
    uint32_t next_retarget;
    time_t retarget_time;
    char error[64];
} net;

void lottup_netwatch_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    next_poll_us = (int64_t) FIRST_POLL_S * 1000000;
}

uint32_t lottup_netwatch_height(void)
{
    return net.height;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static char * https_get(const char * url, int max)
{
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = "Lottup-AxeOS",
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return NULL;
    char * buf = NULL;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        esp_http_client_fetch_headers(client);
        if (esp_http_client_get_status_code(client) == 200) {
            buf = heap_caps_malloc(max + 1, MALLOC_CAP_SPIRAM);
            int len = 0;
            while (buf && len < max) {
                int r = esp_http_client_read(client, buf + len, max - len);
                if (r <= 0) break;
                len += r;
            }
            if (buf) buf[len] = '\0';
        }
    }
    esp_http_client_cleanup(client);
    return buf;
}

bool lottup_netwatch_price(const char * currency, double * price)
{
    if (!lottup_config_get_bool(KEY_ON, true)) return false;
    char * body = https_get(API "/v1/prices", 512);
    cJSON * root = body ? cJSON_Parse(body) : NULL;
    const cJSON * value = cJSON_GetObjectItem(root, currency);
    bool ok = cJSON_IsNumber(value) && value->valuedouble > 0;
    if (ok) *price = value->valuedouble;
    cJSON_Delete(root);
    free(body);
    return ok;
}

static uint32_t get_u32(const char * key)
{
    char buf[16];
    lottup_config_get_str(key, buf, sizeof(buf), "0");
    return (uint32_t) strtoul(buf, NULL, 10);
}

static void set_u32(const char * key, uint32_t value)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%lu", (unsigned long) value);
    lottup_config_set_str(key, buf);
}

static bool is_solo(const char * slug)
{
    for (size_t i = 0; i < sizeof(SOLO_SLUGS) / sizeof(SOLO_SLUGS[0]); i++) {
        if (strcmp(slug, SOLO_SLUGS[i]) == 0) return true;
    }
    return false;
}

static void format_one_in(double p, char * buf, size_t len)
{
    double n = p > 0 ? 1 / p : INFINITY;
    if (!isfinite(n)) snprintf(buf, len, "never");
    else if (n >= 1e6) snprintf(buf, len, "1 in %.1f million", n / 1e6);
    else if (n >= 1e3) snprintf(buf, len, "1 in %.1f thousand", n / 1e3);
    else snprintf(buf, len, "1 in %.0f", n);
}

// Chance of a block in a year at the current hashrate and a network
// difficulty scaled by `factor`.
static double yearly_odds(double factor)
{
    double hashes_per_s = GLOBAL_STATE->SYSTEM_MODULE.hashrate_1h * 1e9;
    double per_block = (double) GLOBAL_STATE->network_nonce_diff * 4294967296.0 * factor;
    if (!(hashes_per_s > 0) || !(per_block > 0)) return 0;
    return -expm1(-365.25 * 86400 * hashes_per_s / per_block);
}

static void format_date(time_t when, char * buf, size_t len)
{
    struct tm local;
    localtime_r(&when, &local);
    strftime(buf, len, "%d %b %Y", &local);
}

// ---------------------------------------------------------------------------
// Solo wins
// ---------------------------------------------------------------------------

static void check_blocks(void)
{
    char * body = https_get(API "/v1/blocks", 64 * 1024);
    cJSON * blocks = body ? cJSON_Parse(body) : NULL;
    free(body);
    if (!cJSON_IsArray(blocks)) {
        cJSON_Delete(blocks);
        return;
    }

    uint32_t last = get_u32(KEY_LAST_HEIGHT);
    uint32_t highest = last;
    bool first_run = last == 0;
    bool alerts = lottup_config_get_bool(KEY_SOLO, true);

    // Oldest first, so several wins are announced in order
    for (int i = cJSON_GetArraySize(blocks) - 1; i >= 0; i--) {
        cJSON * b = cJSON_GetArrayItem(blocks, i);
        cJSON * h = cJSON_GetObjectItem(b, "height");
        cJSON * extras = cJSON_GetObjectItem(b, "extras");
        cJSON * pool = extras ? cJSON_GetObjectItem(extras, "pool") : NULL;
        cJSON * slug = pool ? cJSON_GetObjectItem(pool, "slug") : NULL;
        cJSON * name = pool ? cJSON_GetObjectItem(pool, "name") : NULL;
        if (!cJSON_IsNumber(h) || !cJSON_IsString(slug)) continue;
        uint32_t height = (uint32_t) h->valuedouble;
        if (height > highest) highest = height;
        if (height <= last && !first_run) continue;
        if (!is_solo(slug->valuestring)) continue;

        cJSON * reward = extras ? cJSON_GetObjectItem(extras, "reward") : NULL;
        cJSON * ts = cJSON_GetObjectItem(b, "timestamp");
        double btc = cJSON_IsNumber(reward) ? reward->valuedouble / 1e8 : 0;
        const char * pool_name = cJSON_IsString(name) ? name->valuestring : slug->valuestring;

        char win[128];
        snprintf(win, sizeof(win), "{\"height\":%lu,\"pool\":\"%.40s\",\"time\":%.0f,\"reward\":%.0f}",
                 (unsigned long) height, pool_name, cJSON_IsNumber(ts) ? ts->valuedouble : 0,
                 cJSON_IsNumber(reward) ? reward->valuedouble : 0);
        lottup_config_set_str(KEY_WIN, win);

        if (!first_run && alerts) {
            char msg[200];
            snprintf(msg, sizeof(msg), "A solo miner just found block %lu with %s and won %.2f BTC. It does happen!",
                     (unsigned long) height, pool_name, btc);
            lottup_alerts_send(LOTTUP_ALERT_HIGH, "A solo miner won", msg);
        }
        ESP_LOGI(TAG, "Solo win: block %lu by %s", (unsigned long) height, pool_name);
    }

    if (highest > last) set_u32(KEY_LAST_HEIGHT, highest);
    cJSON_Delete(blocks);
}

// ---------------------------------------------------------------------------
// Difficulty and halving
// ---------------------------------------------------------------------------

static void check_difficulty(void)
{
    char * body = https_get(API "/v1/difficulty-adjustment", 2048);
    cJSON * d = body ? cJSON_Parse(body) : NULL;
    free(body);
    cJSON * change = d ? cJSON_GetObjectItem(d, "difficultyChange") : NULL;
    cJSON * prev = d ? cJSON_GetObjectItem(d, "previousRetarget") : NULL;
    cJSON * remaining = d ? cJSON_GetObjectItem(d, "remainingBlocks") : NULL;
    cJSON * next = d ? cJSON_GetObjectItem(d, "nextRetargetHeight") : NULL;
    cJSON * when = d ? cJSON_GetObjectItem(d, "estimatedRetargetDate") : NULL;
    if (!cJSON_IsNumber(change) || !cJSON_IsNumber(remaining) || !cJSON_IsNumber(next)) {
        cJSON_Delete(d);
        return;
    }

    net.diff_change = change->valuedouble;
    net.prev_change = cJSON_IsNumber(prev) ? prev->valuedouble : 0;
    net.remaining_blocks = (uint32_t) remaining->valuedouble;
    net.next_retarget = (uint32_t) next->valuedouble;
    net.retarget_time = cJSON_IsNumber(when) ? (time_t) (when->valuedouble / 1000) : 0;
    net.height = net.next_retarget - net.remaining_blocks;
    cJSON_Delete(d);

    bool alerts = lottup_config_get_bool(KEY_DATES, true);
    char msg[220], now_odds[32], after_odds[32];

    // A new epoch started: announce the change that just happened
    uint32_t stored = get_u32(KEY_NEXT_RET);
    if (stored != net.next_retarget) {
        if (stored != 0 && alerts) {
            format_one_in(yearly_odds(1), now_odds, sizeof(now_odds));
            snprintf(msg, sizeof(msg), "Bitcoin difficulty just changed by %+.2f%%. Your odds of a block this year are now %s.",
                     net.prev_change, now_odds);
            lottup_alerts_send(LOTTUP_ALERT_INFO, "Difficulty changed", msg);
        }
        set_u32(KEY_NEXT_RET, net.next_retarget);
    }

    // About a day before the change
    if (net.remaining_blocks <= DAY_BLOCKS && get_u32(KEY_PRE_RET) != net.next_retarget) {
        set_u32(KEY_PRE_RET, net.next_retarget);
        if (alerts) {
            format_one_in(yearly_odds(1), now_odds, sizeof(now_odds));
            format_one_in(yearly_odds(1 + net.diff_change / 100), after_odds, sizeof(after_odds));
            snprintf(msg, sizeof(msg), "Bitcoin difficulty changes in about a day, by about %+.1f%%. Your odds of a block this year go from %s to %s.",
                     net.diff_change, now_odds, after_odds);
            lottup_alerts_send(LOTTUP_ALERT_INFO, "Difficulty change tomorrow", msg);
        }
    }
}

static void check_halving(void)
{
    if (!net.height) return;
    uint32_t halving = (net.height / HALVING_EVERY + 1) * HALVING_EVERY;
    int left = (int) (halving - net.height);

    // How many milestones have been passed for this halving
    int passed = 0;
    for (size_t i = 0; i < MILESTONE_COUNT; i++) {
        if (left <= HALVING_MILESTONES[i]) passed = i + 1;
    }

    char stored[24];
    lottup_config_get_str(KEY_HALVING, stored, sizeof(stored), "");
    unsigned long stored_height = 0;
    int stored_passed = 0;
    sscanf(stored, "%lu:%d", &stored_height, &stored_passed);

    bool alerts = lottup_config_get_bool(KEY_DATES, true);
    char msg[200], date[24];

    if (stored_height && stored_height < halving && alerts) {
        // The halving we were counting down to has happened
        double subsidy = 50.0 / (double) (1u << (stored_height / HALVING_EVERY));
        snprintf(msg, sizeof(msg), "The halving happened at block %lu. A block now pays %.4g BTC plus fees. Your odds of finding one stay the same.",
                 stored_height, subsidy);
        lottup_alerts_send(LOTTUP_ALERT_HIGH, "Halving", msg);
    } else if (stored_height == halving && passed > stored_passed && alerts) {
        format_date(time(NULL) + (time_t) left * BLOCK_S, date, sizeof(date));
        int days = (left + DAY_BLOCKS / 2) / DAY_BLOCKS;
        snprintf(msg, sizeof(msg), "The next halving is in about %d day%s (block %lu, around %s). After it, a block pays half as much.",
                 days, days == 1 ? "" : "s", (unsigned long) halving, date);
        lottup_alerts_send(LOTTUP_ALERT_INFO, "Halving countdown", msg);
    }

    if (stored_height != halving || passed != stored_passed) {
        snprintf(stored, sizeof(stored), "%lu:%d", (unsigned long) halving, passed);
        lottup_config_set_str(KEY_HALVING, stored);
    }
}

// ---------------------------------------------------------------------------
// Worker: one short-lived task at a time. Internal RAM stack, as it writes NVS.
// ---------------------------------------------------------------------------

static void worker(void * arg)
{
    bool network = (bool) (intptr_t) arg;
    if (network) {
        check_difficulty();
        check_halving();
        check_blocks();
        net.known = net.height > 0;
        net.updated = time(NULL);
        if (!net.known) {
            strlcpy(net.error, "Could not reach mempool.space", sizeof(net.error));
            next_poll_us = esp_timer_get_time() + (int64_t) FAIL_RETRY_S * 1000000;
        } else {
            net.error[0] = '\0';
        }
    }
    lottup_update_daily();
    busy = false;
    vTaskDelete(NULL);
}

void lottup_netwatch_tick(int64_t now_us)
{
    if (!GLOBAL_STATE || busy || now_us < next_poll_us) return;
    if (time(NULL) < 1600000000) return;   // no clock yet, so no TLS
    next_poll_us = now_us + (int64_t) POLL_S * 1000000;

    bool network = lottup_config_get_bool(KEY_ON, true);
    busy = true;
    if (xTaskCreate(worker, "lottup net", 8192, (void *) (intptr_t) network, 3, NULL) != pdPASS) {
        busy = false;
        next_poll_us = now_us + (int64_t) RETRY_S * 1000000;
    }
}

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------

cJSON * lottup_netwatch_json(void)
{
    cJSON * out = cJSON_CreateObject();
    if (!out) return NULL;
    cJSON_AddBoolToObject(out, "enabled", lottup_config_get_bool(KEY_ON, true));
    cJSON_AddBoolToObject(out, "known", net.known);
    if (net.error[0]) cJSON_AddStringToObject(out, "error", net.error);
    if (net.known) {
        cJSON_AddNumberToObject(out, "updated", (double) net.updated);
        cJSON_AddNumberToObject(out, "height", net.height);

        cJSON * d = cJSON_AddObjectToObject(out, "difficulty");
        cJSON_AddNumberToObject(d, "expectedChange", net.diff_change);
        cJSON_AddNumberToObject(d, "previousChange", net.prev_change);
        cJSON_AddNumberToObject(d, "remainingBlocks", net.remaining_blocks);
        cJSON_AddNumberToObject(d, "retargetHeight", net.next_retarget);
        cJSON_AddNumberToObject(d, "retargetTime", (double) net.retarget_time);

        uint32_t halving = (net.height / HALVING_EVERY + 1) * HALVING_EVERY;
        uint32_t left = halving - net.height;
        cJSON * h = cJSON_AddObjectToObject(out, "halving");
        cJSON_AddNumberToObject(h, "height", halving);
        cJSON_AddNumberToObject(h, "blocksLeft", left);
        cJSON_AddNumberToObject(h, "estimatedTime", (double) (time(NULL) + (time_t) left * BLOCK_S));
        cJSON_AddNumberToObject(h, "subsidyAfter", 50.0 / (double) (1u << (halving / HALVING_EVERY)));
    }

    char win[128];
    if (lottup_config_get_str(KEY_WIN, win, sizeof(win), "") && win[0]) {
        cJSON * w = cJSON_Parse(win);
        if (w) cJSON_AddItemToObject(out, "lastSoloWin", w);
    }
    return out;
}

void lottup_netwatch_settings_json(cJSON * root)
{
    cJSON * s = cJSON_AddObjectToObject(root, "network");
    cJSON_AddBoolToObject(s, "enabled", lottup_config_get_bool(KEY_ON, true));
    cJSON_AddBoolToObject(s, "soloAlerts", lottup_config_get_bool(KEY_SOLO, true));
    cJSON_AddBoolToObject(s, "dateAlerts", lottup_config_get_bool(KEY_DATES, true));
}

bool lottup_netwatch_apply_json(cJSON * root)
{
    cJSON * s = cJSON_GetObjectItem(root, "network");
    if (!cJSON_IsObject(s)) return true;
    cJSON * v;
    if (cJSON_IsBool(v = cJSON_GetObjectItem(s, "enabled"))) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(v));
    if (cJSON_IsBool(v = cJSON_GetObjectItem(s, "soloAlerts"))) lottup_config_set_bool(KEY_SOLO, cJSON_IsTrue(v));
    if (cJSON_IsBool(v = cJSON_GetObjectItem(s, "dateAlerts"))) lottup_config_set_bool(KEY_DATES, cJSON_IsTrue(v));
    // Look again soon with the new settings
    next_poll_us = 0;
    return true;
}
