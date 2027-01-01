#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "asic.h"
#include "autotune_task.h"
#include "global_state.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_events.h"
#include "lottup_watchdog.h"

static const char * TAG = "lottup_watchdog";

#define KEY_ON        "wd_on"
#define KEY_PCT       "wd_pct"        // % of expected hashrate considered healthy
#define KEY_MINUTES   "wd_min"        // how long it must stay low
#define KEY_RESTART   "wd_restart"    // restart mining when it trips

#define DEFAULT_PCT        70
#define DEFAULT_MINUTES    10
// The pool accepted nothing while this many shares were expected at the miner's
// hashrate and the pool's difficulty. By chance alone that happens once in
// 160,000 times, so a small miner on a high difficulty isn't blamed for bad luck.
#define NO_SHARES_EXPECTED 12.0
#define NO_SHARES_MIN      10      // and never sooner than this: a pool can hiccup for a few minutes
#define DOMAIN_STALLED_RATIO 0.25f
#define DOMAIN_MINUTES     5
#define GRACE_S            180        // after boot or a frequency change
#define MAX_RESTARTS       3
#define RESTART_WINDOW_S   (6 * 3600)
#define PAUSE_MS           5000

static GlobalState * GLOBAL_STATE;

static struct {
    int64_t grace_until;
    float last_freq;
    int64_t low_since;
    bool low_alerted;
    uint64_t last_shares;
    int64_t last_share_at;
    bool shares_alerted;
    double expected_shares;      // since the last accepted share
    uint64_t rejected_at_last;
    int64_t last_tick;
    int64_t domains_since;       // when a domain was first seen standing still
    bool domains_alerted;
    int64_t restarts[MAX_RESTARTS];
    bool gave_up;
    char last_event[96];
} wd;

void lottup_watchdog_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    memset(&wd, 0, sizeof(wd));
}

static void reset_timers(int64_t now)
{
    wd.grace_until = now + (int64_t) GRACE_S * 1000000;
    wd.low_since = 0;
    wd.low_alerted = false;
    wd.last_share_at = now;
    wd.last_shares = GLOBAL_STATE->SYSTEM_MODULE.shares_accepted;
    wd.shares_alerted = false;
    wd.expected_shares = 0;
    wd.rejected_at_last = GLOBAL_STATE->SYSTEM_MODULE.shares_rejected;
    wd.last_tick = now;
    wd.domains_since = 0;
}

static int compare_floats(const void * a, const void * b)
{
    float x = *(const float *) a, y = *(const float *) b;
    return (x > y) - (x < y);
}

int lottup_watchdog_stalled_domains(const float * rates, int count, bool * stalled)
{
    float sorted[LOTTUP_WATCHDOG_MAX_DOMAINS];
    if (count > LOTTUP_WATCHDOG_MAX_DOMAINS) count = LOTTUP_WATCHDOG_MAX_DOMAINS;
    for (int i = 0; i < count; i++) stalled[i] = false;
    if (count < 2) return 0;
    memcpy(sorted, rates, count * sizeof(float));
    qsort(sorted, count, sizeof(float), compare_floats);
    float median = sorted[count / 2];
    if (median <= 0) return 0;   // nothing hashes: that is the low hashrate check's business

    int found = 0;
    for (int i = 0; i < count; i++) {
        stalled[i] = rates[i] < median * DOMAIN_STALLED_RATIO;
        if (stalled[i]) found++;
    }
    return found;
}

static bool can_restart(int64_t now)
{
    int recent = 0;
    for (int i = 0; i < MAX_RESTARTS; i++) {
        if (wd.restarts[i] && now - wd.restarts[i] < (int64_t) RESTART_WINDOW_S * 1000000) recent++;
    }
    return recent < MAX_RESTARTS;
}

static void remember_restart(int64_t now)
{
    int oldest = 0;
    for (int i = 1; i < MAX_RESTARTS; i++) {
        if (wd.restarts[i] < wd.restarts[oldest]) oldest = i;
    }
    wd.restarts[oldest] = now;
}

// Power management stops and restarts the ASIC when mining_paused toggles.
static void restart_mining(void)
{
    ESP_LOGW(TAG, "Restarting mining");
    GLOBAL_STATE->SYSTEM_MODULE.mining_paused = true;
    vTaskDelay(pdMS_TO_TICKS(PAUSE_MS));
    GLOBAL_STATE->SYSTEM_MODULE.mining_paused = false;
}

// True when it restarted mining.
static bool trip(int64_t now, lottup_event_t event, const char * title, const char * problem)
{
    char msg[192];
    bool restart = lottup_config_get_bool(KEY_RESTART, true);

    if (restart && can_restart(now)) {
        remember_restart(now);
        wd.gave_up = false;
        snprintf(msg, sizeof(msg), "%s Restarting mining.", problem);
        lottup_alerts_send(LOTTUP_ALERT_HIGH, title, msg);
        snprintf(wd.last_event, sizeof(wd.last_event), "%.70s Restarted mining.", problem);
        restart_mining();
        lottup_events_add(event);
        reset_timers(now);
        ESP_LOGW(TAG, "%s", wd.last_event);
        return true;
    } else if (restart) {
        if (!wd.gave_up) {
            wd.gave_up = true;
            snprintf(msg, sizeof(msg), "%s Mining was already restarted %d times in the last 6 hours, so I'm leaving it alone. Please check the miner.",
                     problem, MAX_RESTARTS);
            lottup_alerts_send(LOTTUP_ALERT_URGENT, title, msg);
        }
        snprintf(wd.last_event, sizeof(wd.last_event), "%.60s Too many restarts, waiting.", problem);
    } else {
        lottup_alerts_send(LOTTUP_ALERT_HIGH, title, problem);
        snprintf(wd.last_event, sizeof(wd.last_event), "%.90s", problem);
    }
    ESP_LOGW(TAG, "%s", wd.last_event);
    return false;
}

void lottup_watchdog_tick(int64_t now)
{
    if (!GLOBAL_STATE) return;
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;

    bool busy = !lottup_config_get_bool(KEY_ON, true)
             || !GLOBAL_STATE->ASIC_initalized
             || sys->mining_paused || sys->overheat_mode || sys->hardware_fault
             || sys->pools_unavailable || AUTOTUNE_is_running();

    if (busy || pm->frequency_value != wd.last_freq || wd.grace_until == 0) {
        wd.last_freq = pm->frequency_value;
        reset_timers(now);
        return;
    }
    if (now < wd.grace_until) return;

    // 1. Hashrate well below what this frequency should give
    float expected = pm->expected_hashrate;
    float actual = sys->hashrate_1m;
    int pct = lottup_config_get_u16(KEY_PCT, DEFAULT_PCT);
    int minutes = lottup_config_get_u16(KEY_MINUTES, DEFAULT_MINUTES);

    if (expected > 0 && actual < expected * pct / 100.0f) {
        if (!wd.low_since) wd.low_since = now;
        if (!wd.low_alerted && now - wd.low_since > (int64_t) minutes * 60 * 1000000) {
            wd.low_alerted = true;
            char problem[160];
            snprintf(problem, sizeof(problem), "Hashrate has been low for %d minutes: %.0f GH/s, expected about %.0f GH/s.",
                     minutes, actual, expected);
            trip(now, LOTTUP_EV_LOW_HASHRATE, "Hashrate low", problem);
            return;
        }
    } else {
        wd.low_since = 0;
        wd.low_alerted = false;
    }

    // 2. Connected, but the pool stopped accepting shares
    if (sys->shares_accepted != wd.last_shares) {
        wd.last_shares = sys->shares_accepted;
        wd.last_share_at = now;
        wd.shares_alerted = false;
        wd.expected_shares = 0;
        wd.rejected_at_last = sys->shares_rejected;
    } else {
        double seconds = (now - wd.last_tick) / 1e6;
        if (GLOBAL_STATE->pool_difficulty > 0 && seconds > 0 && seconds < 60) {
            wd.expected_shares += (double) actual * 1e9 * seconds / (GLOBAL_STATE->pool_difficulty * 4294967296.0);
        }
        if (!wd.shares_alerted && wd.expected_shares >= NO_SHARES_EXPECTED
            && now - wd.last_share_at > (int64_t) NO_SHARES_MIN * 60 * 1000000) {
            wd.shares_alerted = true;
            char problem[200];
            uint64_t rejected = sys->shares_rejected - wd.rejected_at_last;
            int minutes = (int) ((now - wd.last_share_at) / 60000000);
            if (rejected) {
                snprintf(problem, sizeof(problem), "The miner is hashing, but the pool accepted no share in %d minutes and rejected %llu. About %.0f were expected.",
                         minutes, (unsigned long long) rejected, wd.expected_shares);
            } else {
                snprintf(problem, sizeof(problem), "The miner is hashing, but the pool accepted no share in %d minutes. About %.0f were expected.",
                         minutes, wd.expected_shares);
            }
            wd.last_tick = now;
            trip(now, LOTTUP_EV_NO_SHARES, "Hashing, but no shares", problem);
            return;
        }
    }
    wd.last_tick = now;

    // 3. Part of a chip stands still while the rest hashes. It makes no errors,
    // so nothing else notices; starting the chips again usually brings it back.
    int chips = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    int per_chip = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains;
    float rates[LOTTUP_WATCHDOG_MAX_DOMAINS];
    bool stalled[LOTTUP_WATCHDOG_MAX_DOMAINS];
    int count = 0;
    for (int i = 0; i < chips && per_chip > 0; i++) {
        for (int j = 0; j < per_chip && count < LOTTUP_WATCHDOG_MAX_DOMAINS; j++) {
            asic_domain_measurement_t m = { 0 };
            ASIC_get_domain_measurement(GLOBAL_STATE, i, j, &m);
            rates[count++] = m.hashrate;
        }
    }
    if (!lottup_watchdog_stalled_domains(rates, count, stalled)) {
        wd.domains_since = 0;
        wd.domains_alerted = false;
        return;
    }
    if (!wd.domains_since) wd.domains_since = now;
    if (wd.domains_alerted || now - wd.domains_since < (int64_t) DOMAIN_MINUTES * 60 * 1000000) return;

    char problem[160], where[80] = "";
    size_t len = 0;
    for (int i = 0; i < count && len < sizeof(where) - 24; i++) {
        if (stalled[i]) len += snprintf(where + len, sizeof(where) - len, "%schip %d domain %d", len ? ", " : "", i / per_chip + 1, i % per_chip + 1);
    }
    snprintf(problem, sizeof(problem), "Part of the miner stopped hashing while the rest runs (%s), for %d minutes.", where, DOMAIN_MINUTES);
    // After a restart the timers start again; otherwise say it once until it clears.
    wd.domains_alerted = !trip(now, LOTTUP_EV_STALLED_DOMAIN, "Hashing domain stalled", problem);
}

void lottup_watchdog_test(void)
{
    bool restart = lottup_config_get_bool(KEY_RESTART, true);
    lottup_alerts_send(LOTTUP_ALERT_INFO, "Watchdog test",
                       restart ? "This is how a watchdog alert looks. Mining will restart now, as it would for real."
                               : "This is how a watchdog alert looks. Restarting mining is switched off.");
    snprintf(wd.last_event, sizeof(wd.last_event), "Test%s.", restart ? ", restarted mining" : "");
    if (restart) {
        restart_mining();
        reset_timers(esp_timer_get_time());
    }
}

void lottup_watchdog_settings_json(cJSON * root)
{
    cJSON * w = cJSON_AddObjectToObject(root, "watchdog");
    cJSON_AddBoolToObject(w, "enabled", lottup_config_get_bool(KEY_ON, true));
    cJSON_AddNumberToObject(w, "percent", lottup_config_get_u16(KEY_PCT, DEFAULT_PCT));
    cJSON_AddNumberToObject(w, "minutes", lottup_config_get_u16(KEY_MINUTES, DEFAULT_MINUTES));
    cJSON_AddBoolToObject(w, "restartMining", lottup_config_get_bool(KEY_RESTART, true));
    cJSON_AddStringToObject(w, "lastEvent", wd.last_event);
}

bool lottup_watchdog_apply_json(cJSON * root)
{
    cJSON * w = cJSON_GetObjectItem(root, "watchdog");
    if (!cJSON_IsObject(w)) return true;

    cJSON * pct = cJSON_GetObjectItem(w, "percent");
    cJSON * minutes = cJSON_GetObjectItem(w, "minutes");
    if (cJSON_IsNumber(pct) && (pct->valueint < 10 || pct->valueint > 95)) return false;
    if (cJSON_IsNumber(minutes) && (minutes->valueint < 2 || minutes->valueint > 120)) return false;

    if (cJSON_IsNumber(pct)) lottup_config_set_u16(KEY_PCT, pct->valueint);
    if (cJSON_IsNumber(minutes)) lottup_config_set_u16(KEY_MINUTES, minutes->valueint);
    cJSON * enabled = cJSON_GetObjectItem(w, "enabled");
    if (cJSON_IsBool(enabled)) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(enabled));
    cJSON * restart = cJSON_GetObjectItem(w, "restartMining");
    if (cJSON_IsBool(restart)) lottup_config_set_bool(KEY_RESTART, cJSON_IsTrue(restart));
    return true;
}
