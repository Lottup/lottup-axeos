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
#include "lottup_netwatch.h"
#include "lottup_screen.h"

static const char * TAG = "lottup_achievements";

#define KEY_ALERTS  "ach_al"
#define KEY_INIT    "ach_init"   // existing achievements were recorded silently
#define KEY_ADDED   "ach_add"    // the achievements added later were too
#define KEY_NEAR    "nm_diff"    // closest call, kept by lottup_alerts
#define KEY_NIGHTS  "ach_owl"    // "<nights in a row>:<end of the last one>"

#define HOUR_S          3600
#define ADDED_SILENT_S  (2 * HOUR_S)   // the hourly averages need an hour first
#define HALVING_EVERY   210000
#define DAY_BLOCKS      144

typedef enum {
    KIND_BEST, KIND_NEAR, KIND_UPTIME, KIND_TOTAL, KIND_HASHES, KIND_HASHRATE, KIND_EFFICIENCY,
    KIND_SHARES, KIND_NIGHTS, KIND_TUNED, KIND_HALVING, KIND_BLOCK
} kind_t;

typedef struct {
    const char * id;       // NVS key is "a_" + id, so at most 13 characters
    const char * title;
    const char * description;
    kind_t kind;
    double target;         // difficulty, 1/N of a block, seconds, hashes, GH/s, J/TH, shares or nights
    bool added;            // not in the first set: see KEY_ADDED
} achievement_t;

static const achievement_t LIST[] = {
    { "best1m",   "1 M club",        "A share above 1 M",                      KIND_BEST,   1e6, false },
    { "best100m", "100 M club",      "A share above 100 M",                    KIND_BEST,   1e8, false },
    { "best1g",   "1 G club",        "A share above 1 G",                      KIND_BEST,   1e9, false },
    { "best10g",  "10 G club",       "A share above 10 G",                     KIND_BEST,   1e10, false },
    { "best100g", "100 G club",      "A share above 100 G",                    KIND_BEST,   1e11, false },
    { "best1t",   "1 T club",        "A share above 1 T",                      KIND_BEST,   1e12, false },
    { "best10t",  "10 T club",       "A share above 10 T",                     KIND_BEST,   1e13, true },
    { "best100t", "100 T club",      "A share above 100 T",                    KIND_BEST,   1e14, true },
    { "near1e5",  "Near miss",       "A share within 1/100,000 of a block",    KIND_NEAR,   1e5, false },
    { "near1e4",  "Close call",      "A share within 1/10,000 of a block",     KIND_NEAR,   1e4, false },
    { "near1e3",  "Heart stopper",   "A share within 1/1,000 of a block",      KIND_NEAR,   1e3, false },
    { "near1e2",  "Photo finish",    "A share within 1/100 of a block",        KIND_NEAR,   1e2, true },
    { "up7d",     "One week strong", "7 days mining without a restart",        KIND_UPTIME, 7 * 86400.0, false },
    { "up30d",    "Iron miner",      "30 days mining without a restart",       KIND_UPTIME, 30 * 86400.0, false },
    { "up100d",   "Unstoppable",     "100 days mining without a restart",      KIND_UPTIME, 100 * 86400.0, true },
    { "total1y",  "One year of mining", "365 days of mining in total",         KIND_TOTAL,  365 * 86400.0, true },
    { "hash1e",   "Exahasher",       "1 EH of work done (10^18 hashes)",       KIND_HASHES, 1e18, false },
    { "hash10e",  "10 Exahasher",    "10 EH of work done (10^19 hashes)",      KIND_HASHES, 1e19, true },
    { "hash100e", "100 Exahasher",   "100 EH of work done (10^20 hashes)",     KIND_HASHES, 1e20, true },
    { "rate1t",   "1 TH/s club",     "An hour at 1 TH/s on average",           KIND_HASHRATE, 1e3, true },
    { "rate5t",   "5 TH/s club",     "An hour at 5 TH/s on average",           KIND_HASHRATE, 5e3, true },
    { "rate10t",  "10 TH/s club",    "An hour at 10 TH/s on average",          KIND_HASHRATE, 1e4, true },
    { "eff15",    "Sharp shooter",   "An hour below 15 J/TH on average",       KIND_EFFICIENCY, 15, true },
    { "shares",   "Share collector", "100,000 accepted shares without a restart", KIND_SHARES, 1e5, true },
    { "owl7",     "Night owl",       "Mined through 7 nights in a row with Screen at night on", KIND_NIGHTS, 7, true },
    { "tuned",    "Tuned up",        "Finished an autotune run",               KIND_TUNED,  1, false },
    { "halving",  "Halving survivor", "Mining when a halving happened",        KIND_HALVING, 1, true },
    { "block",    "Jackpot",         "Found a Bitcoin block",                  KIND_BLOCK,  1, false },
};
#define COUNT (sizeof(LIST) / sizeof(LIST[0]))

static GlobalState * GLOBAL_STATE;
static uint32_t unlocked_at[COUNT];   // cached from NVS
static bool loaded;

static float best_hour;      // J/TH of the best hour since the restart, 0 = no full hour yet
static bool halving_seen;
static unsigned nights;      // nights in a row
static uint32_t last_night;  // when the last one ended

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
    char owl[24];
    unsigned long end = 0;
    lottup_config_get_str(KEY_NIGHTS, owl, sizeof(owl), "");
    if (sscanf(owl, "%u:%lu", &nights, &end) != 2) nights = 0;
    last_night = end;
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

// Joules per terahash, averaged over an hour of one-minute readings
static void track_efficiency(void)
{
    static float power, hashrate;
    static int minutes;
    float p = GLOBAL_STATE->POWER_MANAGEMENT_MODULE.power;
    if (!(p > 0)) {   // a missing reading would make the hour look better than it was
        power = hashrate = minutes = 0;
        return;
    }
    power += p;
    hashrate += GLOBAL_STATE->SYSTEM_MODULE.hashrate_1m;
    if (++minutes < 60) return;
    if (hashrate > 0) {
        float j_th = power / (hashrate / 1000);
        if (best_hour == 0 || j_th < best_hour) best_hour = j_th;
    }
    power = hashrate = minutes = 0;
}

static void track_halving(void)
{
    static uint32_t last_height;
    uint32_t height = GLOBAL_STATE->block_height > 0 ? (uint32_t) GLOBAL_STATE->block_height : lottup_netwatch_height();
    if (!height) return;
    // A bigger jump is a switch to another chain, not a halving
    if (last_height && height / HALVING_EVERY > last_height / HALVING_EVERY && height - last_height <= DAY_BLOCKS) {
        halving_seen = true;
    }
    last_height = height;
}

// Counts the "Screen at night" periods the miner worked through from start to end
static void track_nights(void)
{
    static bool started, in_night, whole;
    bool night = lottup_screen_night();
    bool mining = GLOBAL_STATE->SYSTEM_MODULE.hashrate_10m > 0;

    if (night) {
        if (!in_night) whole = started;   // false when the miner started during the night
        if (!mining) whole = false;
    } else if (in_night && lottup_screen_night_enabled()) {   // over, not turned off halfway
        uint32_t now = (uint32_t) time(NULL);
        uint32_t since = now - last_night;
        unsigned count = nights;
        if (!whole) count = 0;
        else if (nights == 0 || since > 36 * HOUR_S) count = 1;
        else if (since >= 12 * HOUR_S) count++;   // sooner: the hours were changed, same night
        if (count != nights) {
            char value[24];
            nights = count;
            last_night = now;
            snprintf(value, sizeof(value), "%u:%lu", nights, (unsigned long) last_night);
            lottup_config_set_str(KEY_NIGHTS, value);
        }
    }
    in_night = night;
    started = true;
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
        case KIND_TOTAL:  return (double) SYSTEM_noinit_get_total_uptime_seconds();
        case KIND_HASHES: return SYSTEM_noinit_get_total_hashes();
        // Not a full hour yet right after a restart
        case KIND_HASHRATE: return esp_timer_get_time() / 1000000 >= HOUR_S ? sys->hashrate_1h : 0;
        case KIND_EFFICIENCY: return best_hour;
        case KIND_SHARES: return (double) sys->shares_accepted;
        case KIND_NIGHTS: return nights;
        case KIND_TUNED:  return tuned ? 1 : 0;
        case KIND_HALVING: return halving_seen ? 1 : 0;
        case KIND_BLOCK:  return sys->block_found > 0 ? 1 : 0;
    }
    return 0;
}

static bool reached(const achievement_t * a, double value)
{
    if (a->kind == KIND_NEAR || a->kind == KIND_EFFICIENCY) return value > 0 && value <= a->target;
    return value >= a->target;
}

void lottup_achievements_tick(void)
{
    static int calls;
    if (++calls % 12) return;   // once a minute
    if (!GLOBAL_STATE || time(NULL) < 1600000000) return;
    if (!loaded) load();

    track_efficiency();
    track_halving();
    track_nights();

    bool silent = !lottup_config_get_bool(KEY_INIT, false);
    bool added_silent = !lottup_config_get_bool(KEY_ADDED, false);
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

        if (!silent && !(LIST[i].added && added_silent) && alerts) {
            char msg[160];
            snprintf(msg, sizeof(msg), "Achievement unlocked: %s. %s.", LIST[i].title, LIST[i].description);
            lottup_alerts_send(LOTTUP_ALERT_INFO, "Achievement unlocked", msg);
        }
    }
    // What was already true on the first run is recorded without alerts
    if (silent) lottup_config_set_bool(KEY_INIT, true);
    // The ones added later: the same, on a miner that is updated
    if (added_silent && (silent || esp_timer_get_time() / 1000000 >= ADDED_SILENT_S)) {
        lottup_config_set_bool(KEY_ADDED, true);
    }
}

cJSON * lottup_achievements_json(void)
{
    if (!loaded) load();
    cJSON * arr = cJSON_CreateArray();
    if (!arr || !GLOBAL_STATE) return arr;
    static const char * kinds[] = { "best", "near", "uptime", "uptime", "hashes", "hashrate", "efficiency",
                                    "shares", "nights", "flag", "flag", "flag" };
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
