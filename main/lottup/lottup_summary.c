#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"

#include "autotune_task.h"
#include "global_state.h"
#include "utils.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_history.h"
#include "lottup_summary.h"

static const char * TAG = "lottup_summary";

#define KEY_ON       "ds_on"
#define KEY_TIME     "ds_time"      // minutes after midnight
#define KEY_LAST_DAY "ds_day"       // year * 1000 + day of year of the last summary

#define DEFAULT_TIME (9 * 60)
#define DAY_S        86400

static GlobalState * GLOBAL_STATE;
static volatile double day_best;
static uint64_t shares_at_last_summary;

// Prices are read once per summary, then used for every history record.
static float price_normal, price_cheap;
static int cheap_start, cheap_end;

void lottup_summary_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

void lottup_summary_on_share(double diff)
{
    if (diff > day_best) day_best = diff;
}

static float price_at(time_t when)
{
    if (!(price_cheap > 0)) return price_normal;
    struct tm local;
    localtime_r(&when, &local);
    int minute = local.tm_hour * 60 + local.tm_min;
    bool cheap = cheap_start == cheap_end ? false
               : cheap_start < cheap_end ? (minute >= cheap_start && minute < cheap_end)
                                         : (minute >= cheap_start || minute < cheap_end);
    return cheap ? price_cheap : price_normal;
}

static void format_hashrate(double ghs, char * buf, size_t len)
{
    if (ghs >= 1000) snprintf(buf, len, "%.2f TH/s", ghs / 1000);
    else snprintf(buf, len, "%.0f GH/s", ghs);
}

static void format_one_in(double p, char * buf, size_t len)
{
    double n = p > 0 ? 1 / p : INFINITY;
    if (!isfinite(n)) snprintf(buf, len, "never");
    else if (n >= 1e9) snprintf(buf, len, "1 in %.1f billion", n / 1e9);
    else if (n >= 1e6) snprintf(buf, len, "1 in %.1f million", n / 1e6);
    else if (n >= 1e3) snprintf(buf, len, "1 in %.1f thousand", n / 1e3);
    else snprintf(buf, len, "1 in %.0f", n);
}

// `reset` starts a new day for the share counters (not done for test sends).
static void build_and_send(bool reset)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;

    price_normal = lottup_config_get_float(LOTTUP_KEY_EL_PRICE, 0);
    price_cheap = lottup_config_get_float(LOTTUP_KEY_EL_CHEAP, 0);
    cheap_start = lottup_config_get_u16(LOTTUP_KEY_CHEAP_START, LOTTUP_DEFAULT_CHEAP_START);
    cheap_end = lottup_config_get_u16(LOTTUP_KEY_CHEAP_END, LOTTUP_DEFAULT_CHEAP_END);
    char currency[8];
    lottup_config_get_str(LOTTUP_KEY_EL_CURRENCY, currency, sizeof(currency), "€");

    lottup_history_stats_t st;
    bool have_history = lottup_history_stats(time(NULL) - DAY_S, price_normal > 0 ? price_at : NULL, &st);

    char body[320], part[128], hr[24], best[16], best_ever[16], odds[32];
    body[0] = '\0';

    // Hashrate and time mining
    double avg = have_history && st.mining_records ? st.avg_hashrate : sys->hashrate_1h;
    format_hashrate(avg, hr, sizeof(hr));
    if (have_history) {
        double mining_pct = 100.0 * st.mining_records / st.records;
        if (st.records < 96) {
            snprintf(part, sizeof(part), "%s average, mining %.0f%% of the time (only %.0f hours of history so far). ",
                     hr, mining_pct, st.records / 4.0);
        } else {
            snprintf(part, sizeof(part), "%s average, mining %.0f%% of the time. ", hr, mining_pct);
        }
    } else {
        snprintf(part, sizeof(part), "%s average. ", hr);
    }
    strlcat(body, part, sizeof(body));

    // Shares
    uint64_t shares = sys->shares_accepted >= shares_at_last_summary ? sys->shares_accepted - shares_at_last_summary : sys->shares_accepted;
    if (reset) shares_at_last_summary = sys->shares_accepted;
    suffixString((uint64_t) day_best, best, sizeof(best), 0);
    suffixString(sys->best_nonce_diff, best_ever, sizeof(best_ever), 0);
    snprintf(part, sizeof(part), "%llu shares accepted, best %s (best ever %s). ", (unsigned long long) shares, best, best_ever);
    strlcat(body, part, sizeof(body));
    if (reset) day_best = 0;

    if (sys->block_found > 0) {
        snprintf(part, sizeof(part), "Blocks found: %d! ", sys->block_found);
        strlcat(body, part, sizeof(body));
    }

    // Energy and cost
    if (have_history) {
        if (price_normal > 0) snprintf(part, sizeof(part), "Energy %.2f kWh, cost %.2f %s. ", st.kwh, st.cost, currency);
        else snprintf(part, sizeof(part), "Energy %.2f kWh. ", st.kwh);
        strlcat(body, part, sizeof(body));
    }

    // Odds of a block in a year at today's numbers
    double network = (double) GLOBAL_STATE->network_nonce_diff * 4294967296.0;
    double hashes_per_s = avg * 1e9;
    if (network > 0 && hashes_per_s > 0) {
        double expected_s = network / hashes_per_s;
        format_one_in(-expm1(-365.25 * DAY_S / expected_s), odds, sizeof(odds));
        snprintf(part, sizeof(part), "Odds of a block this year: %s.", odds);
        strlcat(body, part, sizeof(body));
    }

    lottup_alerts_send(LOTTUP_ALERT_INFO, "Daily summary", body);
    ESP_LOGI(TAG, "%s", body);

    // Once a week: what Keep tuned had to do, so slow decline (dust, a tired fan) shows
    int hot, volt, chip;
    float lost;
    if (reset && time(NULL) / DAY_S % 7 == 0 && AUTOTUNE_keep_tuned_week(&hot, &volt, &chip, &lost) && hot + volt + chip > 0) {
        snprintf(body, sizeof(body), "In the last 7 days Keep tuned stepped down for heat or power %d times, raised the voltage %d times and stepped single chips down %d times. That cost about %.1f%% of the hashrate of the tuned settings. Many corrections can mean dust, a tired fan or a warmer room.",
                 hot, volt, chip, lost);
        lottup_alerts_send(LOTTUP_ALERT_INFO, "Keep tuned this week", body);
    }
}

static int today_code(void)
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    return (local.tm_year % 100) * 1000 + local.tm_yday;   // fits in a u16
}

void lottup_summary_tick(void)
{
    static int calls;
    if (++calls % 12) return;   // once a minute is plenty
    if (!GLOBAL_STATE || time(NULL) < 1600000000) return;
    if (!lottup_config_get_bool(KEY_ON, true)) return;

    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    int minute = local.tm_hour * 60 + local.tm_min;
    int at = lottup_config_get_u16(KEY_TIME, DEFAULT_TIME);
    if (minute < at) return;

    int today = today_code();
    if (lottup_config_get_u16(KEY_LAST_DAY, 0) == today) return;
    lottup_config_set_u16(KEY_LAST_DAY, today);
    build_and_send(true);
}

bool lottup_summary_send_now(void)
{
    if (!GLOBAL_STATE || time(NULL) < 1600000000) return false;
    build_and_send(false);
    return true;
}

void lottup_summary_settings_json(cJSON * root)
{
    cJSON * s = cJSON_AddObjectToObject(root, "summary");
    cJSON_AddBoolToObject(s, "enabled", lottup_config_get_bool(KEY_ON, true));
    cJSON_AddNumberToObject(s, "time", lottup_config_get_u16(KEY_TIME, DEFAULT_TIME));
}

bool lottup_summary_apply_json(cJSON * root)
{
    cJSON * s = cJSON_GetObjectItem(root, "summary");
    if (!cJSON_IsObject(s)) return true;
    cJSON * t = cJSON_GetObjectItem(s, "time");
    if (cJSON_IsNumber(t) && (t->valueint < 0 || t->valueint >= 1440)) return false;
    if (cJSON_IsNumber(t)) lottup_config_set_u16(KEY_TIME, t->valueint);
    cJSON * on = cJSON_GetObjectItem(s, "enabled");
    if (cJSON_IsBool(on)) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(on));
    return true;
}
