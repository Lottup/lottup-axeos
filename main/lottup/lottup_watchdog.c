#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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
#define NO_SHARES_MIN      15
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

static void trip(int64_t now, lottup_event_t event, const char * title, const char * problem)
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
    } else if (!wd.shares_alerted && now - wd.last_share_at > (int64_t) NO_SHARES_MIN * 60 * 1000000) {
        wd.shares_alerted = true;
        char problem[160];
        snprintf(problem, sizeof(problem), "No share has been accepted by the pool for %d minutes.", NO_SHARES_MIN);
        trip(now, LOTTUP_EV_NO_SHARES, "No shares", problem);
    }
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
