#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "autotune_task.h"
#include "global_state.h"
#include "nvs_config.h"

#include "lottup_config.h"
#include "lottup_schedule.h"

static const char * TAG = "lottup_schedule";

#define KEY_ON        "sc_on"
#define KEY_START     "sc_start"      // minutes after midnight, cheap window start
#define KEY_END       "sc_end"        // minutes after midnight, cheap window end
#define KEY_CHEAP_F   "sc_cheap_f"
#define KEY_CHEAP_MV  "sc_cheap_mv"
#define KEY_PEAK_F    "sc_peak_f"
#define KEY_PEAK_MV   "sc_peak_mv"
#define KEY_TZ        "sc_tz"

#define DEFAULT_TZ    "WET0WEST,M3.5.0/1,M10.5.0"   // Portugal
#define DEFAULT_START (22 * 60)
#define DEFAULT_END   (8 * 60)

typedef enum { PERIOD_NONE = 0, PERIOD_CHEAP, PERIOD_PEAK } period_t;

static GlobalState * GLOBAL_STATE;
static period_t active_period;

bool lottup_schedule_enabled(void)
{
    return lottup_config_get_bool(KEY_ON, false);
}

static void apply_tz(void)
{
    char tz[48];
    lottup_config_get_str(KEY_TZ, tz, sizeof(tz), DEFAULT_TZ);
    setenv("TZ", tz, 1);
    tzset();
}

static bool in_window(int minute, int start, int end)
{
    if (start == end) return false;
    return start < end ? (minute >= start && minute < end) : (minute >= start || minute < end);
}

static bool clock_ready(void)
{
    return time(NULL) > 1600000000;
}

static void schedule_task(void * arg)
{
    apply_tz();

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(30000));

        if (!lottup_schedule_enabled() || !clock_ready()) {
            active_period = PERIOD_NONE;
            continue;
        }
        if (AUTOTUNE_is_running() || GLOBAL_STATE->SYSTEM_MODULE.overheat_mode) continue;

        time_t now = time(NULL);
        struct tm local;
        localtime_r(&now, &local);
        int minute = local.tm_hour * 60 + local.tm_min;

        bool cheap = in_window(minute, lottup_config_get_u16(KEY_START, DEFAULT_START), lottup_config_get_u16(KEY_END, DEFAULT_END));
        period_t want = cheap ? PERIOD_CHEAP : PERIOD_PEAK;
        if (want == active_period) continue;

        uint16_t freq = lottup_config_get_u16(cheap ? KEY_CHEAP_F : KEY_PEAK_F, 0);
        uint16_t mv = lottup_config_get_u16(cheap ? KEY_CHEAP_MV : KEY_PEAK_MV, 0);
        active_period = want;
        if (!freq || !mv) continue;

        ESP_LOGI(TAG, "%s hours: switching to %u MHz / %u mV", cheap ? "Cheap" : "Peak", freq, mv);
        nvs_config_set_u16(NVS_CONFIG_ASIC_VOLTAGE, mv);
        nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, (float) freq);
    }
}

void lottup_schedule_start(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    // Internal RAM stack: this task reads/writes flash (NVS, SPIFFS), which
    // is not allowed from a task whose stack lives in PSRAM.
    if (xTaskCreate(schedule_task, "lottup schedule", 3072, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Error creating schedule task");
    }
}

void lottup_schedule_settings_json(cJSON * root)
{
    char tz[48];
    cJSON * s = cJSON_AddObjectToObject(root, "schedule");
    cJSON_AddBoolToObject(s, "enabled", lottup_schedule_enabled());
    cJSON_AddNumberToObject(s, "cheapStart", lottup_config_get_u16(KEY_START, DEFAULT_START));
    cJSON_AddNumberToObject(s, "cheapEnd", lottup_config_get_u16(KEY_END, DEFAULT_END));
    cJSON_AddNumberToObject(s, "cheapFrequency", lottup_config_get_u16(KEY_CHEAP_F, 0));
    cJSON_AddNumberToObject(s, "cheapVoltage", lottup_config_get_u16(KEY_CHEAP_MV, 0));
    cJSON_AddNumberToObject(s, "peakFrequency", lottup_config_get_u16(KEY_PEAK_F, 0));
    cJSON_AddNumberToObject(s, "peakVoltage", lottup_config_get_u16(KEY_PEAK_MV, 0));
    lottup_config_get_str(KEY_TZ, tz, sizeof(tz), DEFAULT_TZ);
    cJSON_AddStringToObject(s, "timezone", tz);
    cJSON_AddStringToObject(s, "active", active_period == PERIOD_CHEAP ? "cheap" : active_period == PERIOD_PEAK ? "peak" : "none");
    if (clock_ready()) {
        char buf[8];
        time_t now = time(NULL);
        struct tm local;
        localtime_r(&now, &local);
        strftime(buf, sizeof(buf), "%H:%M", &local);
        cJSON_AddStringToObject(s, "localTime", buf);
    }
}

static bool point_ok(uint16_t freq, uint16_t mv)
{
    if (freq == 0 && mv == 0) return true;  // not configured
    const AsicConfig * asic = &GLOBAL_STATE->DEVICE_CONFIG.family.asic;
    uint16_t flo = UINT16_MAX, fhi = 0, vlo = UINT16_MAX, vhi = 0;
    for (const uint16_t * p = asic->frequency_options; p && *p; p++) { if (*p < flo) flo = *p; if (*p > fhi) fhi = *p; }
    for (const uint16_t * p = asic->voltage_options; p && *p; p++) { if (*p < vlo) vlo = *p; if (*p > vhi) vhi = *p; }
    return freq >= flo && freq <= fhi && mv >= vlo && mv <= vhi;
}

static int get_num(cJSON * obj, const char * name, int fallback)
{
    cJSON * item = cJSON_GetObjectItem(obj, name);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

bool lottup_schedule_apply_json(cJSON * root)
{
    cJSON * s = cJSON_GetObjectItem(root, "schedule");
    if (!cJSON_IsObject(s)) return true;

    int start = get_num(s, "cheapStart", lottup_config_get_u16(KEY_START, DEFAULT_START));
    int end = get_num(s, "cheapEnd", lottup_config_get_u16(KEY_END, DEFAULT_END));
    int cf = get_num(s, "cheapFrequency", lottup_config_get_u16(KEY_CHEAP_F, 0));
    int cv = get_num(s, "cheapVoltage", lottup_config_get_u16(KEY_CHEAP_MV, 0));
    int pf = get_num(s, "peakFrequency", lottup_config_get_u16(KEY_PEAK_F, 0));
    int pv = get_num(s, "peakVoltage", lottup_config_get_u16(KEY_PEAK_MV, 0));

    if (start < 0 || start >= 1440 || end < 0 || end >= 1440) return false;
    if (cf < 0 || cv < 0 || pf < 0 || pv < 0 || cf > 65535 || cv > 65535 || pf > 65535 || pv > 65535) return false;
    if (!point_ok(cf, cv) || !point_ok(pf, pv)) return false;

    cJSON * enabled = cJSON_GetObjectItem(s, "enabled");
    cJSON * tz = cJSON_GetObjectItem(s, "timezone");
    if (cJSON_IsString(tz) && (strlen(tz->valuestring) == 0 || strlen(tz->valuestring) >= 48)) return false;

    lottup_config_set_u16(KEY_START, start);
    lottup_config_set_u16(KEY_END, end);
    lottup_config_set_u16(KEY_CHEAP_F, cf);
    lottup_config_set_u16(KEY_CHEAP_MV, cv);
    lottup_config_set_u16(KEY_PEAK_F, pf);
    lottup_config_set_u16(KEY_PEAK_MV, pv);
    if (cJSON_IsString(tz)) {
        lottup_config_set_str(KEY_TZ, tz->valuestring);
        apply_tz();
    }
    if (cJSON_IsBool(enabled)) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(enabled));

    active_period = PERIOD_NONE;   // re-evaluate on the next tick
    return true;
}
