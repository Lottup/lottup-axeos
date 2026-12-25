#include <time.h>

#include "esp_timer.h"

#include "lottup_config.h"
#include "lottup_screen.h"

#define KEY_ON    "scr_on"
#define KEY_START "scr_start"   // minutes after midnight
#define KEY_END   "scr_end"
#define DEFAULT_START (23 * 60)
#define DEFAULT_END   (8 * 60)

static volatile bool on;
static volatile int start = DEFAULT_START, end = DEFAULT_END;
static volatile int64_t wake_until_us;
static volatile bool logo_request;
static volatile int64_t sleep_since_us;   // 0 = not put to sleep

void lottup_screen_wake(int seconds)
{
    if (seconds < 5) seconds = 5;
    if (seconds > 86400) seconds = 86400;
    sleep_since_us = 0;
    wake_until_us = esp_timer_get_time() + (int64_t) seconds * 1000000;
    logo_request = true;
}

void lottup_screen_sleep(void)
{
    wake_until_us = 0;
    logo_request = false;
    sleep_since_us = esp_timer_get_time();
}

bool lottup_screen_asleep(uint32_t inactive_ms)
{
    int64_t since = sleep_since_us;
    if (!since) return false;
    // Any activity after going to sleep (the BOOT button, a found block)
    // ends it. Allow a moment for the activity of the sleep request itself.
    int64_t last_activity = esp_timer_get_time() - (int64_t) inactive_ms * 1000;
    if (last_activity > since + 500000) {
        sleep_since_us = 0;
        return false;
    }
    return true;
}

bool lottup_screen_take_logo_request(void)
{
    if (!logo_request) return false;
    logo_request = false;
    return true;
}

bool lottup_screen_awake(void)
{
    return esp_timer_get_time() < wake_until_us;
}

void lottup_screen_init(void)
{
    on = lottup_config_get_bool(KEY_ON, false);
    start = lottup_config_get_u16(KEY_START, DEFAULT_START);
    end = lottup_config_get_u16(KEY_END, DEFAULT_END);
}

bool lottup_screen_night_enabled(void)
{
    return on;
}

bool lottup_screen_night(void)
{
    if (!on || start == end) return false;
    time_t now = time(NULL);
    if (now < 1600000000) return false;   // no clock yet
    struct tm local;
    localtime_r(&now, &local);
    int minute = local.tm_hour * 60 + local.tm_min;
    return start < end ? (minute >= start && minute < end)
                       : (minute >= start || minute < end);
}

void lottup_screen_settings_json(cJSON * root)
{
    cJSON * s = cJSON_AddObjectToObject(root, "screen");
    cJSON_AddBoolToObject(s, "nightOff", on);
    cJSON_AddNumberToObject(s, "start", start);
    cJSON_AddNumberToObject(s, "end", end);
    cJSON_AddBoolToObject(s, "offNow", lottup_screen_night());
}

bool lottup_screen_apply_json(cJSON * root)
{
    cJSON * s = cJSON_GetObjectItem(root, "screen");
    if (!cJSON_IsObject(s)) return true;
    cJSON * a = cJSON_GetObjectItem(s, "start");
    cJSON * b = cJSON_GetObjectItem(s, "end");
    if ((cJSON_IsNumber(a) && (a->valueint < 0 || a->valueint >= 1440)) ||
        (cJSON_IsNumber(b) && (b->valueint < 0 || b->valueint >= 1440))) return false;
    if (cJSON_IsNumber(a)) { lottup_config_set_u16(KEY_START, a->valueint); start = a->valueint; }
    if (cJSON_IsNumber(b)) { lottup_config_set_u16(KEY_END, b->valueint); end = b->valueint; }
    cJSON * v = cJSON_GetObjectItem(s, "nightOff");
    if (cJSON_IsBool(v)) { lottup_config_set_bool(KEY_ON, cJSON_IsTrue(v)); on = cJSON_IsTrue(v); }
    return true;
}
