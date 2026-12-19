#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"

#include "autotune_task.h"
#include "global_state.h"
#include "nvs_config.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_quiet.h"

static const char * TAG = "lottup_quiet";

#define KEY_ON       "qt_on"
#define KEY_CAP      "qt_cap"       // fan cap, %
#define KEY_SCHED    "qt_sched"     // only during the hours below
#define KEY_START    "qt_start"     // minutes after midnight
#define KEY_END      "qt_end"
#define KEY_MAX_TEMP "kt_temp"      // the autotune's ASIC limit (shared with Keep tuned)
#define KEY_MAX_VR   "kt_vr"

#define DEFAULT_CAP     50
#define DEFAULT_START   (22 * 60)
#define DEFAULT_END     (7 * 60)
#define STEP_MHZ        25
#define EVALUATE_S      30
#define STEP_UP_AFTER_S 300

static GlobalState * GLOBAL_STATE;
static volatile float fan_cap = 100;

static struct {
    bool active;
    uint16_t base_freq;       // frequency before quiet mode lowered it, 0 if untouched
    uint16_t set_freq;        // what quiet mode last set
    int64_t last_eval;
    int64_t cool_since;
    char last_event[96];
} qt;

void lottup_quiet_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

float lottup_quiet_fan_cap(void)
{
    return fan_cap;
}

bool lottup_quiet_active(void)
{
    return qt.active;
}

static bool in_window(int minute, int start, int end)
{
    if (start == end) return true;   // same start and end: all day
    return start < end ? (minute >= start && minute < end) : (minute >= start || minute < end);
}

static bool wanted_now(void)
{
    if (!lottup_config_get_bool(KEY_ON, false)) return false;
    if (!lottup_config_get_bool(KEY_SCHED, false)) return true;
    time_t now = time(NULL);
    if (now < 1600000000) return false;   // no clock yet: only "always" works
    struct tm local;
    localtime_r(&now, &local);
    return in_window(local.tm_hour * 60 + local.tm_min,
                     lottup_config_get_u16(KEY_START, DEFAULT_START), lottup_config_get_u16(KEY_END, DEFAULT_END));
}

static uint16_t current_freq(void)
{
    return (uint16_t) lroundf(nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
}

static void set_freq(uint16_t freq, const char * why)
{
    nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, (float) freq);
    qt.set_freq = freq;
    snprintf(qt.last_event, sizeof(qt.last_event), "%s: now %u MHz", why, freq);
    ESP_LOGI(TAG, "%s", qt.last_event);
}

static void leave(void)
{
    // Put the frequency back, unless someone changed it in the meantime.
    if (qt.base_freq && current_freq() == qt.set_freq) {
        set_freq(qt.base_freq, "Quiet mode over");
    }
    qt.base_freq = 0;
    qt.active = false;
    fan_cap = 100;
}

void lottup_quiet_tick(int64_t now)
{
    if (!GLOBAL_STATE) return;
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;

    // Never quiet during an autotune run (it would skew the measurements).
    bool want = wanted_now() && !AUTOTUNE_is_running();
    if (!want) {
        if (qt.active) leave();
        return;
    }
    if (!qt.active) {
        qt.active = true;
        qt.base_freq = 0;
        qt.cool_since = 0;
        snprintf(qt.last_event, sizeof(qt.last_event), "Quiet mode on");
        ESP_LOGI(TAG, "Quiet mode on");
    }
    fan_cap = lottup_config_get_u16(KEY_CAP, DEFAULT_CAP);

    if (now - qt.last_eval < (int64_t) EVALUATE_S * 1000000) return;
    qt.last_eval = now;
    if (!GLOBAL_STATE->ASIC_initalized || sys->overheat_mode || sys->mining_paused) return;

    PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    float temp = fmaxf(pm->chip_temp_avg, pm->chip_temp2_avg);
    float max_temp = lottup_config_get_float(KEY_MAX_TEMP, 68);
    float max_vr = lottup_config_get_float(KEY_MAX_VR, 80);
    uint16_t freq = current_freq();

    // A manual change while quiet: take it as the new starting point.
    if (qt.base_freq && freq != qt.set_freq) qt.base_freq = 0;

    uint16_t lo = UINT16_MAX;
    for (const uint16_t * p = GLOBAL_STATE->DEVICE_CONFIG.family.asic.frequency_options; p && *p; p++) if (*p < lo) lo = *p;

    if ((temp > max_temp || pm->vr_temp > max_vr) && freq - STEP_MHZ >= lo) {
        if (!qt.base_freq) qt.base_freq = freq;
        qt.cool_since = 0;
        char why[64];
        snprintf(why, sizeof(why), "Too warm with the fan capped (ASIC %.0f C)", temp);
        set_freq(freq - STEP_MHZ, why);
        return;
    }

    if (qt.base_freq && freq < qt.base_freq && temp < max_temp - 4 && pm->vr_temp < max_vr - 6) {
        if (!qt.cool_since) qt.cool_since = now;
        if (now - qt.cool_since > (int64_t) STEP_UP_AFTER_S * 1000000) {
            qt.cool_since = 0;
            uint16_t f = freq + STEP_MHZ > qt.base_freq ? qt.base_freq : freq + STEP_MHZ;
            set_freq(f, "Cool enough to speed up");
            if (f == qt.base_freq) qt.base_freq = 0;
        }
    } else {
        qt.cool_since = 0;
    }
}

void lottup_quiet_settings_json(cJSON * root)
{
    cJSON * q = cJSON_AddObjectToObject(root, "quiet");
    cJSON_AddBoolToObject(q, "enabled", lottup_config_get_bool(KEY_ON, false));
    cJSON_AddNumberToObject(q, "fanCap", lottup_config_get_u16(KEY_CAP, DEFAULT_CAP));
    cJSON_AddBoolToObject(q, "scheduled", lottup_config_get_bool(KEY_SCHED, false));
    cJSON_AddNumberToObject(q, "start", lottup_config_get_u16(KEY_START, DEFAULT_START));
    cJSON_AddNumberToObject(q, "end", lottup_config_get_u16(KEY_END, DEFAULT_END));
    cJSON_AddBoolToObject(q, "active", qt.active);
    cJSON_AddStringToObject(q, "lastEvent", qt.last_event);
}

bool lottup_quiet_apply_json(cJSON * root)
{
    cJSON * q = cJSON_GetObjectItem(root, "quiet");
    if (!cJSON_IsObject(q)) return true;
    cJSON * cap = cJSON_GetObjectItem(q, "fanCap");
    cJSON * start = cJSON_GetObjectItem(q, "start");
    cJSON * end = cJSON_GetObjectItem(q, "end");
    if (cJSON_IsNumber(cap) && (cap->valueint < 20 || cap->valueint > 100)) return false;
    if (cJSON_IsNumber(start) && (start->valueint < 0 || start->valueint >= 1440)) return false;
    if (cJSON_IsNumber(end) && (end->valueint < 0 || end->valueint >= 1440)) return false;

    if (cJSON_IsNumber(cap)) lottup_config_set_u16(KEY_CAP, cap->valueint);
    if (cJSON_IsNumber(start)) lottup_config_set_u16(KEY_START, start->valueint);
    if (cJSON_IsNumber(end)) lottup_config_set_u16(KEY_END, end->valueint);
    cJSON * on = cJSON_GetObjectItem(q, "enabled");
    if (cJSON_IsBool(on)) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(on));
    cJSON * sched = cJSON_GetObjectItem(q, "scheduled");
    if (cJSON_IsBool(sched)) lottup_config_set_bool(KEY_SCHED, cJSON_IsTrue(sched));
    return true;
}
