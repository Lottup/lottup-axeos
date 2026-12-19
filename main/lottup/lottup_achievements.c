#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "autotune_task.h"
#include "global_state.h"
#include "system.h"

#include "lottup_achievements.h"
#include "lottup_alerts.h"
#include "lottup_config.h"

static const char * TAG = "lottup_achievements";

#define KEY_ALERTS  "ach_al"
#define KEY_INIT    "ach_init"   // existing achievements were recorded silently
#define KEY_NEAR    "nm_diff"    // closest call, kept by lottup_alerts

typedef enum { KIND_BEST, KIND_NEAR, KIND_UPTIME, KIND_HASHES, KIND_TUNED, KIND_BLOCK } kind_t;

typedef struct {
    const char * id;       // NVS key is "a_" + id, so at most 13 characters
    const char * title;
    const char * description;
    kind_t kind;
    double target;         // difficulty, 1/N of a block, seconds or hashes
} achievement_t;

static const achievement_t LIST[] = {
    { "best1m",   "1 M club",        "A share above 1 M",                      KIND_BEST,   1e6 },
    { "best100m", "100 M club",      "A share above 100 M",                    KIND_BEST,   1e8 },
    { "best1g",   "1 G club",        "A share above 1 G",                      KIND_BEST,   1e9 },
    { "best10g",  "10 G club",       "A share above 10 G",                     KIND_BEST,   1e10 },
    { "best100g", "100 G club",      "A share above 100 G",                    KIND_BEST,   1e11 },
    { "best1t",   "1 T club",        "A share above 1 T",                      KIND_BEST,   1e12 },
    { "near1e5",  "Near miss",       "A share within 1/100,000 of a block",    KIND_NEAR,   1e5 },
    { "near1e4",  "Close call",      "A share within 1/10,000 of a block",     KIND_NEAR,   1e4 },
    { "near1e3",  "Heart stopper",   "A share within 1/1,000 of a block",      KIND_NEAR,   1e3 },
    { "up7d",     "One week strong", "7 days mining without a restart",        KIND_UPTIME, 7 * 86400.0 },
    { "up30d",    "Iron miner",      "30 days mining without a restart",       KIND_UPTIME, 30 * 86400.0 },
    { "hash1e",   "Exahasher",       "1 EH of work done (10^18 hashes)",       KIND_HASHES, 1e18 },
    { "tuned",    "Tuned up",        "Finished an autotune run",               KIND_TUNED,  1 },
    { "block",    "Jackpot",         "Found a Bitcoin block",                  KIND_BLOCK,  1 },
};
#define COUNT (sizeof(LIST) / sizeof(LIST[0]))

static GlobalState * GLOBAL_STATE;
static uint32_t unlocked_at[COUNT];   // cached from NVS
static bool loaded;

void lottup_achievements_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

static void key_for(size_t i, char * buf, size_t len)
{
    snprintf(buf, len, "a_%s", LIST[i].id);
}

static void load(void)
{
    char key[16], value[16];
    for (size_t i = 0; i < COUNT; i++) {
        key_for(i, key, sizeof(key));
        lottup_config_get_str(key, value, sizeof(value), "0");
        unlocked_at[i] = (uint32_t) strtoul(value, NULL, 10);
    }
    loaded = true;
}

static bool autotune_done(void)
{
    cJSON * st = AUTOTUNE_status_json();
    cJSON * state = st ? cJSON_GetObjectItem(st, "state") : NULL;
    bool done = cJSON_IsString(state) && strcmp(state->valuestring, "done") == 0;
    cJSON_Delete(st);
    return done;
}

// Current value towards the target, in the target's unit
static double current_value(const achievement_t * a, bool tuned)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    switch (a->kind) {
        case KIND_BEST:   return (double) sys->best_nonce_diff;
        case KIND_NEAR: {
            double closest = lottup_config_get_float(KEY_NEAR, 0);
            double network = (double) GLOBAL_STATE->network_nonce_diff;
            // as "1/N of a block": a bigger closest call means a smaller N
            return closest > 0 && network > 0 ? network / closest : 0;
        }
        case KIND_UPTIME: return esp_timer_get_time() / 1e6;
        case KIND_HASHES: return SYSTEM_noinit_get_total_hashes();
        case KIND_TUNED:  return tuned ? 1 : 0;
        case KIND_BLOCK:  return sys->block_found > 0 ? 1 : 0;
    }
    return 0;
}

static bool reached(const achievement_t * a, double value)
{
    if (a->kind == KIND_NEAR) return value > 0 && value <= a->target;
    return value >= a->target;
}

void lottup_achievements_tick(void)
{
    static int calls;
    if (++calls % 12) return;   // once a minute
    if (!GLOBAL_STATE || time(NULL) < 1600000000) return;
    if (!loaded) load();

    bool silent = !lottup_config_get_bool(KEY_INIT, false);
    bool alerts = lottup_config_get_bool(KEY_ALERTS, true);
    bool tuned = autotune_done();

    for (size_t i = 0; i < COUNT; i++) {
        if (unlocked_at[i]) continue;
        if (!reached(&LIST[i], current_value(&LIST[i], tuned))) continue;

        char key[16], value[16];
        unlocked_at[i] = (uint32_t) time(NULL);
        key_for(i, key, sizeof(key));
        snprintf(value, sizeof(value), "%lu", (unsigned long) unlocked_at[i]);
        lottup_config_set_str(key, value);
        ESP_LOGI(TAG, "Unlocked: %s", LIST[i].title);

        if (!silent && alerts) {
            char msg[160];
            snprintf(msg, sizeof(msg), "Achievement unlocked: %s. %s.", LIST[i].title, LIST[i].description);
            lottup_alerts_send(LOTTUP_ALERT_INFO, "Achievement unlocked", msg);
        }
    }
    // What was already true on the first run is recorded without alerts
    if (silent) lottup_config_set_bool(KEY_INIT, true);
}

cJSON * lottup_achievements_json(void)
{
    if (!loaded) load();
    cJSON * arr = cJSON_CreateArray();
    if (!arr || !GLOBAL_STATE) return arr;
    static const char * kinds[] = { "best", "near", "uptime", "hashes", "flag", "flag" };
    bool tuned = autotune_done();
    for (size_t i = 0; i < COUNT; i++) {
        cJSON * a = cJSON_CreateObject();
        cJSON_AddStringToObject(a, "id", LIST[i].id);
        cJSON_AddStringToObject(a, "title", LIST[i].title);
        cJSON_AddStringToObject(a, "description", LIST[i].description);
        cJSON_AddStringToObject(a, "kind", kinds[LIST[i].kind]);
        cJSON_AddNumberToObject(a, "target", LIST[i].target);
        cJSON_AddNumberToObject(a, "value", current_value(&LIST[i], tuned));
        cJSON_AddNumberToObject(a, "unlocked", unlocked_at[i]);
        cJSON_AddItemToArray(arr, a);
    }
    return arr;
}

void lottup_achievements_settings_json(cJSON * root)
{
    cJSON * s = cJSON_AddObjectToObject(root, "achievements");
    cJSON_AddBoolToObject(s, "alerts", lottup_config_get_bool(KEY_ALERTS, true));
}

bool lottup_achievements_apply_json(cJSON * root)
{
    cJSON * s = cJSON_GetObjectItem(root, "achievements");
    if (!cJSON_IsObject(s)) return true;
    cJSON * v = cJSON_GetObjectItem(s, "alerts");
    if (cJSON_IsBool(v)) lottup_config_set_bool(KEY_ALERTS, cJSON_IsTrue(v));
    return true;
}
