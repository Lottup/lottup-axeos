#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "connect.h"
#include "global_state.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_health.h"
#include "lottup_history.h"
#include <time.h>

static const char * TAG = "lottup_health";

#define KEY_ON          "hl_on"
#define KEY_PSU         "hl_psu"   // what the power supply is rated for, in watts; 0 = not entered

// A supply run near its rating gets hot and ages fast. Autotune and Keep tuned
// stay under CAP; a warning comes when the miner still draws more than WARN.
#define PSU_CAP_RATIO   0.80f
#define PSU_WARN_RATIO  0.83f
#define PSU_AFTER_S     600
#define PSU_MIN_W       10
#define PSU_MAX_W       2000

#define FAN_MIN_PERC    25        // only judge the fan when it's asked to spin
#define FAN_MIN_RPM     500
#define FAN_AFTER_S     60
#define VIN_LOW_RATIO   0.96f     // 4.8 V on a 5 V board
#define VIN_AFTER_S     120
#define RSSI_WEAK       -78       // dBm
#define RSSI_AFTER_S    600
#define REALERT_S       (6 * 3600)

// Cooling trend: how hard the fan works per watt, now versus the best it was.
#define KEY_COOL_BASE     "cl_base"
#define KEY_COOL_ALERTED  "cl_alert"     // unix day of the last alert
#define COOL_CHECK_S      (6 * 3600)
#define COOL_WINDOW_S     (3 * 86400)
#define COOL_MIN_RECORDS  (2 * 96)       // two days of 15 minute records
#define COOL_WORSE_RATIO  1.30f
#define COOL_MIN_FAN      60.0f
#define COOL_REALERT_DAYS 7

typedef struct {
    int64_t since;        // when the problem started, 0 if fine
    int64_t last_alert;
    bool alerted;
} problem_t;

static GlobalState * GLOBAL_STATE;
static problem_t fan, vin, wifi, psu;
static char last_event[96];
static float cool_now, cool_fan;
static int64_t last_cool_check;

void lottup_health_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

// Tracks one condition; sends the alert once it has lasted `after_s`, and an
// all-clear when it goes away.
static void track(problem_t * p, bool bad, int64_t now, int after_s, const char * title, const char * msg, const char * ok_msg)
{
    if (!bad) {
        if (p->alerted) {
            lottup_alerts_send(LOTTUP_ALERT_INFO, title, ok_msg);
            snprintf(last_event, sizeof(last_event), "%s: back to normal", title);
        }
        p->since = 0;
        p->alerted = false;
        return;
    }
    if (!p->since) p->since = now;
    if (now - p->since < (int64_t) after_s * 1000000) return;
    if (p->alerted && now - p->last_alert < (int64_t) REALERT_S * 1000000) return;

    p->alerted = true;
    p->last_alert = now;
    lottup_alerts_send(LOTTUP_ALERT_HIGH, title, msg);
    snprintf(last_event, sizeof(last_event), "%s", title);
    ESP_LOGW(TAG, "%s: %s", title, msg);
}

static void check_cooling(void)
{
    time_t t = time(NULL);
    if (t < 1600000000) return;
    double fpw, fan;
    if (lottup_history_fan_per_watt(t - COOL_WINDOW_S, &fpw, &fan) < COOL_MIN_RECORDS || fpw <= 0) return;
    cool_now = (float) fpw;
    cool_fan = (float) fan;

    // The baseline is the best (lowest) effort seen so far, e.g. right after a clean.
    float base = lottup_config_get_float(KEY_COOL_BASE, 0);
    if (base <= 0 || fpw < base) {
        lottup_config_set_float(KEY_COOL_BASE, (float) fpw);
        return;
    }
    if (fpw < base * COOL_WORSE_RATIO || fan < COOL_MIN_FAN) return;

    uint16_t today = (uint16_t) (t / 86400 % 65536);
    uint16_t last = lottup_config_get_u16(KEY_COOL_ALERTED, 0);
    if (last && (uint16_t) (today - last) < COOL_REALERT_DAYS) return;
    lottup_config_set_u16(KEY_COOL_ALERTED, today);

    char msg[256];
    snprintf(msg, sizeof(msg),
             "Over the last 3 days the fan has had to work %.0f%% harder for the same power than at its best, and now runs at %.0f%% on average. "
             "Time to clean the heatsink and fan, or the room is warmer than it used to be.",
             (fpw / base - 1) * 100, fan);
    lottup_alerts_send(LOTTUP_ALERT_HIGH, "Cooling getting worse", msg);
    snprintf(last_event, sizeof(last_event), "Cooling getting worse");
    ESP_LOGW(TAG, "%s", msg);
}

float lottup_health_power_cap(void)
{
    uint16_t rated = lottup_config_get_u16(KEY_PSU, 0);
    return rated ? rated * PSU_CAP_RATIO : 0;
}

void lottup_health_reset_cooling(void)
{
    lottup_config_set_float(KEY_COOL_BASE, 0);
    lottup_config_set_u16(KEY_COOL_ALERTED, 0);
    last_cool_check = 0;
}

void lottup_health_tick(int64_t now)
{
    if (!GLOBAL_STATE || !lottup_config_get_bool(KEY_ON, true)) return;

    if ((!last_cool_check || now - last_cool_check > (int64_t) COOL_CHECK_S * 1000000) && time(NULL) > 1600000000) {
        last_cool_check = now;
        check_cooling();
    }
    PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    char msg[192];

    // Fan asked to spin but not turning
    // Only once a tachometer reading has been seen: some boards don't report RPM.
    static bool has_tach;
    if (pm->fan_rpm > 0) has_tach = true;
    bool fan_bad = has_tach && pm->fan_perc >= FAN_MIN_PERC && pm->fan_rpm < FAN_MIN_RPM;
    snprintf(msg, sizeof(msg), "The fan is set to %.0f%% but reads %u RPM. It may be stuck, unplugged or failing. Without it the chip will overheat.",
             pm->fan_perc, pm->fan_rpm);
    track(&fan, fan_bad, now, FAN_AFTER_S, "Fan problem", msg, "The fan is spinning normally again.");

    // Input voltage sagging (weak power supply or thin cable)
    float nominal_mv = GLOBAL_STATE->DEVICE_CONFIG.family.nominal_voltage * 1000.0f;
    bool vin_bad = nominal_mv > 0 && pm->voltage > 1000 && pm->voltage < nominal_mv * VIN_LOW_RATIO;
    snprintf(msg, sizeof(msg), "Input voltage is %.2f V, below the %.1f V it should be. A weak power supply or a thin cable causes errors and restarts.",
             pm->voltage / 1000.0f, nominal_mv / 1000.0f);
    track(&vin, vin_bad, now, VIN_AFTER_S, "Power supply low", msg, "Input voltage is back to normal.");

    // Drawing close to what the power supply is rated for
    uint16_t rated = lottup_config_get_u16(KEY_PSU, 0);
    bool psu_bad = rated && pm->power > rated * PSU_WARN_RATIO;
    char psu_msg[320];
    snprintf(psu_msg, sizeof(psu_msg), "The miner draws %.0f W from a power supply rated for %u W (%.0f%%). That close to its rating it runs hot and wears out fast. Lower the power limit on the Autotune page to %.0f W or less, or use a bigger supply.",
             pm->power, rated, rated ? pm->power / rated * 100 : 0, rated * PSU_CAP_RATIO);
    track(&psu, psu_bad, now, PSU_AFTER_S, "Power supply near its limit", psu_msg, "The miner draws a safe share of the power supply's rating again.");

    // Weak Wi-Fi
    int8_t rssi = 0;
    bool have_rssi = GLOBAL_STATE->SYSTEM_MODULE.is_connected && get_wifi_current_rssi(&rssi) == ESP_OK && rssi < 0;
    bool wifi_bad = have_rssi && rssi < RSSI_WEAK;
    snprintf(msg, sizeof(msg), "Wi-Fi signal is weak (%d dBm) and has been for a while. That can cost shares and connections; try moving the miner or the router closer.",
             rssi);
    track(&wifi, wifi_bad, now, RSSI_AFTER_S, "Weak Wi-Fi", msg, "Wi-Fi signal is fine again.");
}

void lottup_health_settings_json(cJSON * root)
{
    cJSON * h = cJSON_AddObjectToObject(root, "health");
    cJSON_AddBoolToObject(h, "enabled", lottup_config_get_bool(KEY_ON, true));
    cJSON_AddStringToObject(h, "lastEvent", last_event);
    cJSON_AddNumberToObject(h, "psuWatts", lottup_config_get_u16(KEY_PSU, 0));
    float base = lottup_config_get_float(KEY_COOL_BASE, 0);
    cJSON * c = cJSON_AddObjectToObject(h, "cooling");
    cJSON_AddBoolToObject(c, "ready", base > 0 && cool_now > 0);
    cJSON_AddNumberToObject(c, "effortVsBest", base > 0 && cool_now > 0 ? (cool_now / base - 1) * 100 : 0);
    cJSON_AddNumberToObject(c, "averageFan", cool_fan);
}

bool lottup_health_apply_json(cJSON * root)
{
    cJSON * h = cJSON_GetObjectItem(root, "health");
    if (!cJSON_IsObject(h)) return true;
    cJSON * rated = cJSON_GetObjectItem(h, "psuWatts");
    if (cJSON_IsNumber(rated) && rated->valueint != 0 && (rated->valueint < PSU_MIN_W || rated->valueint > PSU_MAX_W)) return false;
    if (cJSON_IsNumber(rated)) lottup_config_set_u16(KEY_PSU, (uint16_t) rated->valueint);
    cJSON * on = cJSON_GetObjectItem(h, "enabled");
    if (cJSON_IsBool(on)) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(on));
    return true;
}
