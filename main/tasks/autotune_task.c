#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "autotune_task.h"
#include "global_state.h"
#include "nvs_config.h"
#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_schedule.h"
#include "lottup_quiet.h"

static const char * TAG = "autotune";

#define VOLTAGE_STEP_MV        25
#define FREQUENCY_STEP_MHZ     25
#define START_FREQ_BELOW_MHZ   50   // first frequency = ASIC default - this
#define START_VOLT_BELOW_MV    50   // first voltage   = ASIC default - this
#define SETTLE_S               90
#define COME_DOWN_S            60   // of the settling: after a step down, readings may still be those of the point before
#define MEASURE_S              240
#define SAMPLE_EVERY_S         5
#define MIN_ERROR_IMPROVEMENT  0.5f // stop raising voltage below this gain
#define MAX_RESULTS            48
#define REFINE_STEP_MHZ        6    // the PLL rounds to the nearest reachable step
#define REFINE_STEPS           3
#define REFINE_STEP_MV         12
#define CONFIRM_S              480  // longer measurement of the final point
#define MAX_SAMPLES            (CONFIRM_S / SAMPLE_EVERY_S)

// Keep-tuned settings (Lottup NVS namespace)
#define KT_KEY_ON     "kt_on"
#define KT_KEY_FREQ   "kt_freq"
#define KT_KEY_MV     "kt_mv"
#define KT_KEY_TEMP   "kt_temp"
#define KT_KEY_VR     "kt_vr"
#define KT_KEY_POWER  "kt_power"
#define KT_KEY_ERR    "kt_err"
#define AT_KEY_TABLE  "at_table"   // the measurements of the last full run

// Bounds for user-supplied limits. The power management task already throttles
// at 75 °C (ASIC) and 105 °C (VR); the autotune always stays below that.
#define LIMIT_TEMP_MIN     45.0f
#define LIMIT_TEMP_MAX     70.0f
#define LIMIT_VR_TEMP_MIN  50.0f
#define LIMIT_VR_TEMP_MAX  90.0f
#define LIMIT_POWER_MIN    5.0f
#define LIMIT_ERROR_MIN    0.5f
#define LIMIT_ERROR_MAX    10.0f

typedef enum {
    STATE_IDLE = 0,
    STATE_RUNNING,
    STATE_DONE,
    STATE_STOPPED,
    STATE_ABORTED,
} autotune_state_t;

typedef struct {
    uint16_t freq;
    uint16_t mv;
    float hashrate;    // GH/s, average
    float error_pct;   // %, average
    float power;       // W, average
    float temp;        // °C, max
    float vr_temp;     // °C, max
    bool ok;
    char note[48];
} autotune_result_t;

typedef struct {
    autotune_state_t state;
    autotune_params_t params;
    char message[96];

    uint16_t orig_freq;
    uint16_t orig_mv;
    uint16_t cur_freq;
    uint16_t cur_mv;
    const char * phase;     // "settling" | "measuring"
    int64_t phase_end_us;
    int64_t started_us;

    autotune_result_t results[MAX_RESULTS];
    int result_count;
    int best_index;         // applied point, -1 if none
} autotune_t;

static GlobalState * GLOBAL_STATE;
static TaskHandle_t task_handle;
static SemaphoreHandle_t lock;
static autotune_t at;
static volatile bool stop_requested;

typedef enum { STEP_OK, STEP_LIMIT, STEP_STOP, STEP_ABORT } step_outcome_t;

static float valid_hashrate(const autotune_result_t * r)
{
    return r->hashrate * (1.0f - r->error_pct / 100.0f);
}

static float joules_per_th(const autotune_result_t * r)
{
    float th = valid_hashrate(r) / 1000.0f;
    return th > 0 ? r->power / th : INFINITY;
}

static void options_range(const uint16_t * options, uint16_t * lo, uint16_t * hi)
{
    *lo = UINT16_MAX;
    *hi = 0;
    for (const uint16_t * p = options; p && *p; p++) {
        if (*p < *lo) *lo = *p;
        if (*p > *hi) *hi = *p;
    }
}

static void set_message(const char * msg)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(at.message, msg, sizeof(at.message));
    xSemaphoreGive(lock);
    ESP_LOGI(TAG, "%s", msg);
}

static void apply_point(uint16_t freq, uint16_t mv)
{
    // The power management task picks these up from NVS on its next loop.
    nvs_config_set_u16(NVS_CONFIG_ASIC_VOLTAGE, mv);
    nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, (float) freq);
}

static bool settings_changed_by_user(uint16_t freq, uint16_t mv)
{
    return nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE) != mv
        || (uint16_t) lroundf(nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY)) != freq;
}

// Returns NULL if all limits are respected, otherwise a short reason.
// `coming_down`: the miner has just been set lower, so temperature and power over
// the limit still belong to the previous point and are not counted yet.
static const char * check_limits(char * buf, size_t len, bool coming_down)
{
    PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    float temp = fmaxf(pm->chip_temp_avg, pm->chip_temp2_avg);

    if (pm->chip_temp_avg <= 0) {
        snprintf(buf, len, "invalid ASIC temperature reading");
    } else if (!coming_down && temp > at.params.max_temp) {
        snprintf(buf, len, "ASIC %.1f C > %.0f C", temp, at.params.max_temp);
    } else if (!coming_down && pm->vr_temp > at.params.max_vr_temp) {
        snprintf(buf, len, "VR %.1f C > %.0f C", pm->vr_temp, at.params.max_vr_temp);
    } else if (!coming_down && pm->power > at.params.max_power) {
        snprintf(buf, len, "power %.1f W > %.0f W", pm->power, at.params.max_power);
    } else {
        return NULL;
    }
    return buf;
}

static const char * check_health(void)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    if (sys->overheat_mode) return "the miner entered overheat mode";
    if (sys->mining_paused) return "mining was paused";
    if (sys->hardware_fault) return "hardware fault";
    if (!GLOBAL_STATE->ASIC_initalized) return "the ASIC stopped";
    return NULL;
}

static step_outcome_t run_point(uint16_t freq, uint16_t mv, int measure_s, autotune_result_t * r)
{
    memset(r, 0, sizeof(*r));
    r->freq = freq;
    r->mv = mv;

    // A step down from what the miner ran at until now: from the settings before the
    // run, or from a higher point of the run.
    uint16_t prev_freq = (uint16_t) lroundf(nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    uint16_t prev_mv = nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
    bool step_down = freq <= prev_freq && mv <= prev_mv && (freq < prev_freq || mv < prev_mv);

    apply_point(freq, mv);

    xSemaphoreTake(lock, portMAX_DELAY);
    at.cur_freq = freq;
    at.cur_mv = mv;
    xSemaphoreGive(lock);

    char msg[96];
    snprintf(msg, sizeof(msg), "Testing %u MHz / %u mV", freq, mv);
    set_message(msg);

    float hr_sum[MAX_SAMPLES], err_sum[MAX_SAMPLES], pw_sum[MAX_SAMPLES];
    if (measure_s > CONFIRM_S) measure_s = CONFIRM_S;
    int samples = 0;

    for (int phase = 0; phase < 2; phase++) {
        int duration = phase == 0 ? SETTLE_S : measure_s;

        xSemaphoreTake(lock, portMAX_DELAY);
        at.phase = phase == 0 ? "settling" : "measuring";
        at.phase_end_us = esp_timer_get_time() + (int64_t) duration * 1000000;
        xSemaphoreGive(lock);

        for (int s = 1; s <= duration; s++) {
            vTaskDelay(pdMS_TO_TICKS(1000));

            if (stop_requested) return STEP_STOP;

            const char * health = check_health();
            if (health) {
                strlcpy(r->note, health, sizeof(r->note));
                return STEP_ABORT;
            }
            if (settings_changed_by_user(freq, mv)) {
                strlcpy(r->note, "settings changed by the user", sizeof(r->note));
                return STEP_ABORT;
            }

            char reason[48];
            if (check_limits(reason, sizeof(reason), step_down && phase == 0 && s <= COME_DOWN_S)) {
                strlcpy(r->note, reason, sizeof(r->note));
                return STEP_LIMIT;
            }

            if (phase == 1) {
                PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
                r->temp = fmaxf(r->temp, fmaxf(pm->chip_temp_avg, pm->chip_temp2_avg));
                r->vr_temp = fmaxf(r->vr_temp, pm->vr_temp);
                if (s % SAMPLE_EVERY_S == 0 && samples < MAX_SAMPLES) {
                    hr_sum[samples] = GLOBAL_STATE->SYSTEM_MODULE.current_hashrate;
                    err_sum[samples] = GLOBAL_STATE->SYSTEM_MODULE.error_percentage;
                    pw_sum[samples] = pm->power;
                    samples++;
                }
            }
        }
    }

    // Drop the first quarter: the firmware averages are still converging.
    int first = samples / 4;
    int n = samples - first;
    if (n <= 0) {
        strlcpy(r->note, "no samples", sizeof(r->note));
        return STEP_ABORT;
    }
    for (int i = first; i < samples; i++) {
        r->hashrate += hr_sum[i];
        r->error_pct += err_sum[i];
        r->power += pw_sum[i];
    }
    r->hashrate /= n;
    r->error_pct /= n;
    r->power /= n;
    r->ok = true;

    ESP_LOGI(TAG, "%u MHz / %u mV: %.1f GH/s, error %.2f%%, valid %.1f GH/s, %.1f W, %.2f J/TH, ASIC %.1f C, VR %.1f C",
             freq, mv, r->hashrate, r->error_pct, valid_hashrate(r), r->power, joules_per_th(r), r->temp, r->vr_temp);
    return STEP_OK;
}

static autotune_result_t * add_result(void)
{
    if (at.result_count >= MAX_RESULTS) return NULL;
    return &at.results[at.result_count];
}

static void finish(autotune_state_t state, const char * msg, bool restore)
{
    if (restore) {
        apply_point(at.orig_freq, at.orig_mv);
    }
    nvs_config_set_bool(NVS_CONFIG_AUTOTUNE_ACTIVE, false);
    if (state != STATE_STOPPED && lottup_alerts_autotune_enabled()) {
        lottup_alerts_send(state == STATE_DONE ? LOTTUP_ALERT_INFO : LOTTUP_ALERT_HIGH,
                           state == STATE_DONE ? "Autotune finished" : "Autotune aborted", msg);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    at.state = state;
    at.phase = NULL;
    strlcpy(at.message, msg, sizeof(at.message));
    xSemaphoreGive(lock);
    ESP_LOGI(TAG, "%s", msg);
}

// Runs one extra point (refine or confirm) and records it. Returns false if the
// run has ended (stopped or aborted); *out gets the result index or -1.
static bool extra_point(uint16_t freq, uint16_t mv, int measure_s, const char * label, int * out, step_outcome_t * outcome)
{
    *out = -1;
    autotune_result_t * r = add_result();
    if (!r) {
        *outcome = STEP_LIMIT;
        return true;
    }
    *outcome = run_point(freq, mv, measure_s, r);
    if (!r->note[0] && label) strlcpy(r->note, label, sizeof(r->note));
    xSemaphoreTake(lock, portMAX_DELAY);
    at.result_count++;
    xSemaphoreGive(lock);
    *out = at.result_count - 1;

    if (*outcome == STEP_STOP) {
        finish(STATE_STOPPED, "Stopped. Original settings restored.", true);
        return false;
    }
    if (*outcome == STEP_ABORT) {
        char msg[96];
        snprintf(msg, sizeof(msg), "Aborted: %s", r->note);
        bool restore = strcmp(r->note, "mining was paused") == 0 || strcmp(r->note, "no samples") == 0
                       || strcmp(r->note, "hardware fault") == 0;
        finish(STATE_ABORTED, msg, restore);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// The measurements of the last full run are kept, so they are still there after
// a restart, and so a changed limit doesn't need the whole search again: the
// best measured point that fits the new limits is known already.
// ---------------------------------------------------------------------------

#define TABLE_LEN   3600   // 48 rows fit; the settings store takes strings up to 4000
#define TABLE_NOTE  20

typedef struct {
    int64_t at;            // seconds since 1970, 0 when the clock wasn't set
    int profile;
    float max_power;
    int best;              // the row that was applied
    int count;
    autotune_result_t rows[MAX_RESULTS];
} saved_table_t;

// "time|profile|max power|best row" and then a row per point:
// "MHz,mV,GH/s,error %,W,ASIC C,VR C,ok,note;"
static void table_write(const autotune_result_t * rows, int count, int best, int64_t when, int profile, float max_power, char * buf, size_t len)
{
    size_t used = snprintf(buf, len, "%lld|%d|%.1f|%d\n", (long long) when, profile, max_power, best);
    for (int i = 0; i < count && used < len; i++) {
        const autotune_result_t * r = &rows[i];
        char note[TABLE_NOTE + 1] = "-";
        if (r->note[0]) {
            snprintf(note, sizeof(note), "%s", r->note);
            for (char * c = note; *c; c++) if (*c == ';' || *c == ',' || *c == '\n') *c = ' ';
        }
        int n = snprintf(buf + used, len - used, "%u,%u,%.0f,%.2f,%.1f,%.1f,%.1f,%d,%s;", r->freq, r->mv, r->hashrate, r->error_pct, r->power,
                         r->temp, r->vr_temp, r->ok ? 1 : 0, note);
        if (n < 0 || (size_t) n >= len - used) {
            buf[used] = '\0';   // no half rows
            break;
        }
        used += n;
    }
}

static bool table_read(const char * text, saved_table_t * table)
{
    memset(table, 0, sizeof(*table));
    long long when;
    int used = 0;
    if (sscanf(text, "%lld|%d|%f|%d\n%n", &when, &table->profile, &table->max_power, &table->best, &used) != 4 || !used) return false;
    table->at = when;
    const char * p = text + used;
    while (*p && table->count < MAX_RESULTS) {
        autotune_result_t * r = &table->rows[table->count];
        unsigned freq, mv;
        int ok;
        char note[TABLE_NOTE + 1];
        used = 0;
        if (sscanf(p, "%u,%u,%f,%f,%f,%f,%f,%d,%20[^;];%n", &freq, &mv, &r->hashrate, &r->error_pct, &r->power, &r->temp, &r->vr_temp, &ok, note, &used) != 9
            || !used) break;
        r->freq = (uint16_t) freq;
        r->mv = (uint16_t) mv;
        r->ok = ok != 0;
        if (strcmp(note, "-")) snprintf(r->note, sizeof(r->note), "%s", note);
        table->count++;
        p += used;
    }
    return table->count > 0;
}

// The best measured point for the profile that stays inside the limits asked
// for now. -1 when the run never measured one.
static int table_pick(const saved_table_t * table, const autotune_params_t * params)
{
    int best = -1;
    for (int i = 0; i < table->count; i++) {
        const autotune_result_t * r = &table->rows[i];
        if (!r->ok || r->power > params->max_power || r->temp > params->max_temp || r->vr_temp > params->max_vr_temp
            || r->error_pct > params->error_target) continue;
        if (best < 0) {
            best = i;
            continue;
        }
        const autotune_result_t * b = &table->rows[best];
        bool wins = params->profile == AUTOTUNE_PROFILE_EFFICIENCY ? joules_per_th(r) < joules_per_th(b) : valid_hashrate(r) > valid_hashrate(b);
        if (wins) best = i;
    }
    return best;
}

static saved_table_t * saved_table;   // read once, kept
static bool saved_table_valid;

static const saved_table_t * load_table(void)
{
    if (saved_table) return saved_table_valid ? saved_table : NULL;
    saved_table = calloc(1, sizeof(saved_table_t));
    char * text = malloc(TABLE_LEN);
    if (saved_table && text && lottup_config_get_str(AT_KEY_TABLE, text, TABLE_LEN, "")) {
        saved_table_valid = table_read(text, saved_table);
    }
    free(text);
    if (!saved_table) return NULL;
    return saved_table_valid ? saved_table : NULL;
}

static void save_table(int best)
{
    char * text = malloc(TABLE_LEN);
    if (!text) return;
    time_t now = time(NULL);
    table_write(at.results, at.result_count, best, now > 1600000000 ? (int64_t) now : 0, at.params.profile, at.params.max_power, text, TABLE_LEN);
    lottup_config_set_str(AT_KEY_TABLE, text);
    xSemaphoreTake(lock, portMAX_DELAY);   // the status page reads it
    if (!saved_table) saved_table = calloc(1, sizeof(saved_table_t));
    if (saved_table) saved_table_valid = table_read(text, saved_table);
    xSemaphoreGive(lock);
    free(text);
}

static bool better(const autotune_result_t * a, const autotune_result_t * b)
{
    return at.params.profile == AUTOTUNE_PROFILE_EFFICIENCY ? joules_per_th(a) < joules_per_th(b)
                                                           : valid_hashrate(a) > valid_hashrate(b);
}

static void run(void)
{
    const AsicConfig * asic = &GLOBAL_STATE->DEVICE_CONFIG.family.asic;
    uint16_t freq_lo, freq_hi, mv_lo, mv_hi;
    options_range(asic->frequency_options, &freq_lo, &freq_hi);
    options_range(asic->voltage_options, &mv_lo, &mv_hi);

    uint16_t freq = asic->default_frequency_mhz - START_FREQ_BELOW_MHZ;
    if (freq < freq_lo) freq = freq_lo;
    uint16_t mv = asic->default_voltage_mv - START_VOLT_BELOW_MV;
    if (mv < mv_lo) mv = mv_lo;

    ESP_LOGI(TAG, "Range %u-%u MHz, %u-%u mV, limits ASIC %.0f C, VR %.0f C, %.0f W, error target %.1f%%",
             freq_lo, freq_hi, mv_lo, mv_hi, at.params.max_temp, at.params.max_vr_temp, at.params.max_power, at.params.error_target);

    bool full_search = !at.params.quick && !at.params.from_table;
    if (at.params.from_table) {
        // The last full run already measured what fits these limits: go there,
        // check that it still holds, then fine-tune and confirm as usual.
        const saved_table_t * table = load_table();
        autotune_params_t fit = at.params;
        bool held = false;
        // A point measured just under a limit can be just over it today: then the
        // next one down, three tries at most.
        for (int i = 0; i < 3 && table && !held; i++) {
            int row = table_pick(table, &fit);
            if (row < 0) break;
            ESP_LOGI(TAG, "From the last run: %u MHz / %u mV", table->rows[row].freq, table->rows[row].mv);
            step_outcome_t outcome;
            int idx;
            if (!extra_point(table->rows[row].freq, table->rows[row].mv, MEASURE_S, "from the last run", &idx, &outcome)) return;
            held = outcome == STEP_OK && idx >= 0 && at.results[idx].ok;
            fit.max_power = table->rows[row].power - 0.1f;
        }
        if (held) goto pick;
        // Nothing saved that fits, or it no longer holds (a warmer room, say): search.
        ESP_LOGI(TAG, "The last run has no point that fits and holds, running the full search");
        xSemaphoreTake(lock, portMAX_DELAY);
        at.params.from_table = false;
        xSemaphoreGive(lock);
        full_search = true;
    }

    if (at.params.quick) {
        // Quick re-tune: measure the current point, add a little voltage if the
        // chip is making errors, then fine-tune and confirm as usual.
        uint16_t f = (uint16_t) lroundf(nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
        uint16_t v = nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
        if (f < freq_lo) f = freq_lo;
        if (f > freq_hi) f = freq_hi;
        if (v < mv_lo) v = mv_lo;
        if (v > mv_hi) v = mv_hi;
        ESP_LOGI(TAG, "Quick re-tune from %u MHz / %u mV", f, v);
        step_outcome_t outcome;
        int idx;
        for (int i = 0; i < 3; i++) {
            if (!extra_point(f, v, MEASURE_S, i == 0 ? "starting point" : "more voltage", &idx, &outcome)) return;
            if (i == 0 && outcome == STEP_LIMIT && idx >= 0) {
                // The current settings are already over a limit, for instance after
                // the power limit was lowered: search from the bottom instead.
                ESP_LOGI(TAG, "Starting point is over a limit (%s), running the full search", at.results[idx].note);
                xSemaphoreTake(lock, portMAX_DELAY);
                at.params.quick = false;
                xSemaphoreGive(lock);
                full_search = true;
                break;
            }
            if (outcome != STEP_OK || at.results[idx].error_pct <= at.params.error_target) break;
            if (v + REFINE_STEP_MV > mv_hi) break;
            v += REFINE_STEP_MV;
        }
        if (at.params.quick) goto pick;
    }

    bool limit_hit = false;

    for (; freq <= freq_hi && !limit_hit; freq += FREQUENCY_STEP_MHZ) {
        int best_here = -1;
        float prev_err = -1;

        while (mv <= mv_hi) {
            autotune_result_t * r = add_result();
            if (!r) {
                limit_hit = true;
                break;
            }

            step_outcome_t outcome = run_point(freq, mv, MEASURE_S, r);

            xSemaphoreTake(lock, portMAX_DELAY);
            at.result_count++;
            xSemaphoreGive(lock);

            if (outcome == STEP_STOP) {
                finish(STATE_STOPPED, "Stopped. Original settings restored.", true);
                return;
            }
            if (outcome == STEP_ABORT) {
                char msg[96];
                snprintf(msg, sizeof(msg), "Aborted: %s", r->note);
                // Leave the settings alone if the user changed them, or if the
                // firmware's own protection (overheat, fault) has taken over.
                bool restore = strcmp(r->note, "mining was paused") == 0
                            || strcmp(r->note, "no samples") == 0
                            || strcmp(r->note, "hardware fault") == 0;
                finish(STATE_ABORTED, msg, restore);
                return;
            }
            if (outcome == STEP_LIMIT) {
                limit_hit = true;   // more voltage or frequency only runs hotter
                break;
            }

            if (best_here < 0 || valid_hashrate(r) > valid_hashrate(&at.results[best_here])) {
                best_here = at.result_count - 1;
            }
            if (r->error_pct <= at.params.error_target) break;
            if (prev_err >= 0 && prev_err - r->error_pct < MIN_ERROR_IMPROVEMENT) {
                strlcpy(r->note, "more voltage stopped helping", sizeof(r->note));
                break;
            }
            prev_err = r->error_pct;
            mv += VOLTAGE_STEP_MV;
        }

        if (best_here >= 0) mv = at.results[best_here].mv;
        if (mv > mv_hi) break;
    }

pick:
    // Pick the best point for the chosen profile.
    int best = -1;
    for (int i = 0; i < at.result_count; i++) {
        const autotune_result_t * r = &at.results[i];
        if (!r->ok) continue;
        if (best < 0 || better(r, &at.results[best])) best = i;
    }

    if (best < 0) {
        finish(STATE_DONE, "No usable point found. Original settings restored.", true);
        return;
    }
    int coarse_best = best;

    // Refine: small steps around the best point.
    step_outcome_t outcome;
    int idx;
    // (Refining stops by itself at the first limit or error.)
    {
        if (at.params.profile == AUTOTUNE_PROFILE_EFFICIENCY) {
            // A little less voltage at the same frequency
            for (int i = 1; i <= 2; i++) {
                uint16_t v = at.results[best].mv - REFINE_STEP_MV;
                if (v < mv_lo) break;
                if (!extra_point(at.results[best].freq, v, MEASURE_S, "fine tuning", &idx, &outcome)) return;
                if (outcome != STEP_OK || at.results[idx].error_pct > at.params.error_target) break;
                if (better(&at.results[idx], &at.results[best])) best = idx; else break;
            }
        } else {
            // A little more frequency at the same voltage
            for (int i = 1; i <= REFINE_STEPS; i++) {
                uint16_t f = at.results[best].freq + REFINE_STEP_MHZ;
                if (f > freq_hi) break;
                if (!extra_point(f, at.results[best].mv, MEASURE_S, "fine tuning", &idx, &outcome)) return;
                if (outcome != STEP_OK || at.results[idx].error_pct > at.params.error_target) break;
                if (better(&at.results[idx], &at.results[best])) best = idx; else break;
            }
        }
    }

    // Confirm the winner with a longer measurement before settling on it.
    set_message("Confirming the best point with a longer measurement");
    if (!extra_point(at.results[best].freq, at.results[best].mv, CONFIRM_S, "confirmation", &idx, &outcome)) return;
    bool confirmed = idx >= 0 && outcome == STEP_OK && at.results[idx].ok
                  && at.results[idx].error_pct <= fmaxf(at.params.error_target * 1.5f, at.results[best].error_pct + 1.0f);
    if (confirmed) {
        best = idx;
    } else {
        // idx is -1 when the result table was already full
        if (idx >= 0) strlcpy(at.results[idx].note, "not confirmed", sizeof(at.results[idx].note));
        best = coarse_best;
    }

    const autotune_result_t * b = &at.results[best];
    apply_point(b->freq, b->mv);

    char msg[96];
    snprintf(msg, sizeof(msg), "Done. Applied %u MHz / %u mV (%.0f GH/s valid, %.1f J/TH).",
             b->freq, b->mv, valid_hashrate(b), joules_per_th(b));
    xSemaphoreTake(lock, portMAX_DELAY);
    at.best_index = best;
    xSemaphoreGive(lock);
    lottup_config_set_u16(KT_KEY_FREQ, b->freq);
    lottup_config_set_u16(KT_KEY_MV, b->mv);
    lottup_config_set_float(KT_KEY_TEMP, at.params.max_temp);
    lottup_config_set_float(KT_KEY_VR, at.params.max_vr_temp);
    lottup_config_set_float(KT_KEY_POWER, at.params.max_power);
    lottup_config_set_float(KT_KEY_ERR, at.params.error_target);
    if (full_search) save_table(best);   // a short run doesn't replace what the full search measured
    finish(STATE_DONE, msg, false);
}

// ---------------------------------------------------------------------------
// Keep tuned: small corrections between full runs, as the room warms up or
// cools down. Never goes above the point the last autotune run found.
// ---------------------------------------------------------------------------

#define KT_TICK_S          10
#define KT_EVALUATE_S      600     // decide every 10 minutes
#define KT_COOL_EVALS      6       // an hour of headroom before stepping back up
#define KT_EXTRA_MV        50      // never more than this above the tuned voltage

static struct {
    int ticks;
    int samples;
    double temp, vr, power, err, fan;
    int cool_evals;
    int high_err_evals;
    uint16_t last_freq, last_mv;   // what keep-tuned last saw or set
    char last_action[96];
} kt;

static void kt_reset_window(void)
{
    kt.ticks = kt.samples = 0;
    kt.temp = kt.vr = kt.power = kt.err = kt.fan = 0;
}

static void kt_set(uint16_t freq, uint16_t mv, const char * why)
{
    apply_point(freq, mv);
    kt.last_freq = freq;
    kt.last_mv = mv;
    snprintf(kt.last_action, sizeof(kt.last_action), "%s: now %u MHz / %u mV", why, freq, mv);
    ESP_LOGI(TAG, "Keep tuned: %s", kt.last_action);
    if (lottup_alerts_autotune_enabled()) lottup_alerts_send(LOTTUP_ALERT_INFO, "Keep tuned", kt.last_action);
}

static void keep_tuned_tick(void)
{
    if (!lottup_config_get_bool(KT_KEY_ON, false) || lottup_schedule_enabled() || lottup_quiet_active() || check_health()) {
        kt_reset_window();
        kt.last_freq = 0;
        return;
    }

    uint16_t cur_freq = (uint16_t) lroundf(nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    uint16_t cur_mv = nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);

    // A manual change becomes the new tuned point.
    if (kt.last_freq && (cur_freq != kt.last_freq || cur_mv != kt.last_mv)) {
        lottup_config_set_u16(KT_KEY_FREQ, cur_freq);
        lottup_config_set_u16(KT_KEY_MV, cur_mv);
        snprintf(kt.last_action, sizeof(kt.last_action), "Settings changed by hand, now keeping %u MHz / %u mV", cur_freq, cur_mv);
        kt_reset_window();
    }
    kt.last_freq = cur_freq;
    kt.last_mv = cur_mv;

    PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    kt.temp += fmaxf(pm->chip_temp_avg, pm->chip_temp2_avg);
    kt.vr += pm->vr_temp;
    kt.power += pm->power;
    kt.err += GLOBAL_STATE->SYSTEM_MODULE.error_percentage;
    kt.fan += pm->fan_perc;
    kt.samples++;
    if (++kt.ticks * KT_TICK_S < KT_EVALUATE_S) return;

    float temp = kt.temp / kt.samples, vr = kt.vr / kt.samples, power = kt.power / kt.samples, err = kt.err / kt.samples;
    float fan = kt.fan / kt.samples;
    kt_reset_window();

    float max_temp = lottup_config_get_float(KT_KEY_TEMP, 68);
    float max_vr = lottup_config_get_float(KT_KEY_VR, 80);
    // Without an autotune run there is no limit saved yet: use the board's default
    float max_power = lottup_config_get_float(KT_KEY_POWER, AUTOTUNE_default_max_power());
    float target = lottup_config_get_float(KT_KEY_ERR, 3);
    uint16_t tuned_freq = lottup_config_get_u16(KT_KEY_FREQ, cur_freq);
    uint16_t tuned_mv = lottup_config_get_u16(KT_KEY_MV, cur_mv);

    const AsicConfig * asic = &GLOBAL_STATE->DEVICE_CONFIG.family.asic;
    uint16_t freq_lo, freq_hi, mv_lo, mv_hi;
    options_range(asic->frequency_options, &freq_lo, &freq_hi);
    options_range(asic->voltage_options, &mv_lo, &mv_hi);

    // The fan holds the ASIC near its target temperature, so temperature alone
    // says little: it's only "hot" past the limit, or near it with the fan
    // nearly flat out.
    char why[64];
    bool hot = temp > max_temp || vr > max_vr - 2 || power > max_power || (temp > max_temp - 1 && fan > 95);
    if (hot) {
        kt.cool_evals = 0;
        if (cur_freq - FREQUENCY_STEP_MHZ >= freq_lo) {
            snprintf(why, sizeof(why), "Running hot (ASIC %.0f C, VR %.0f C, fan %.0f%%, %.1f W)", temp, vr, fan, power);
            kt_set(cur_freq - FREQUENCY_STEP_MHZ, cur_mv, why);
        }
        return;
    }

    if (err > target * 2) {
        if (++kt.high_err_evals >= 2 && cur_mv + VOLTAGE_STEP_MV <= mv_hi && cur_mv + VOLTAGE_STEP_MV <= tuned_mv + KT_EXTRA_MV
            && power < max_power - 1) {
            kt.high_err_evals = 0;
            snprintf(why, sizeof(why), "ASIC errors up to %.1f%%", err);
            kt_set(cur_freq, cur_mv + VOLTAGE_STEP_MV, why);
        }
    } else {
        kt.high_err_evals = 0;
    }

    if (cur_freq < tuned_freq && temp < max_temp - 1 && vr < max_vr - 8 && fan < 80 && power < max_power - 1) {
        if (++kt.cool_evals >= KT_COOL_EVALS) {
            kt.cool_evals = 0;
            uint16_t f = cur_freq + FREQUENCY_STEP_MHZ;
            if (f > tuned_freq) f = tuned_freq;
            kt_set(f, cur_mv, "Cooler again");
        }
    } else {
        kt.cool_evals = 0;
    }
}

void AUTOTUNE_set_keep_tuned(bool enabled)
{
    if (enabled && !lottup_config_get_u16(KT_KEY_FREQ, 0)) {
        // No autotune run yet: keep the current settings as the tuned point.
        lottup_config_set_u16(KT_KEY_FREQ, (uint16_t) lroundf(nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY)));
        lottup_config_set_u16(KT_KEY_MV, nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE));
    }
    lottup_config_set_bool(KT_KEY_ON, enabled);
    kt_reset_window();
    kt.last_freq = 0;
    snprintf(kt.last_action, sizeof(kt.last_action), enabled ? "Watching" : "Off");
}

static void keep_tuned_json(cJSON * root)
{
    cJSON * k = cJSON_AddObjectToObject(root, "keepTuned");
    cJSON_AddBoolToObject(k, "enabled", lottup_config_get_bool(KT_KEY_ON, false));
    cJSON_AddBoolToObject(k, "pausedBySchedule", lottup_schedule_enabled());
    cJSON_AddBoolToObject(k, "pausedByQuiet", lottup_quiet_active());
    cJSON_AddNumberToObject(k, "tunedFrequency", lottup_config_get_u16(KT_KEY_FREQ, 0));
    cJSON_AddNumberToObject(k, "tunedVoltage", lottup_config_get_u16(KT_KEY_MV, 0));
    cJSON_AddStringToObject(k, "lastAction", kt.last_action);
}

void AUTOTUNE_task(void * pvParameters)
{
    if (!lock) lock = xSemaphoreCreateMutex();
    GLOBAL_STATE = (GlobalState *) pvParameters;
    task_handle = xTaskGetCurrentTaskHandle();

    while (1) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(KT_TICK_S * 1000))) {
            stop_requested = false;
            run();
            kt_reset_window();
            kt.last_freq = 0;
        } else {
            keep_tuned_tick();
        }
    }
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

esp_err_t AUTOTUNE_start(const autotune_params_t * params)
{
    if (!lock) lock = xSemaphoreCreateMutex();
    if (!task_handle || !GLOBAL_STATE) return ESP_ERR_INVALID_STATE;
    if (AUTOTUNE_is_running()) return ESP_ERR_INVALID_STATE;
    if (check_health()) return ESP_ERR_INVALID_STATE;
    if (GLOBAL_STATE->SELF_TEST_MODULE.is_active) return ESP_ERR_INVALID_STATE;

    float power_cap = GLOBAL_STATE->DEVICE_CONFIG.family.max_power;
    if (params->max_temp < LIMIT_TEMP_MIN || params->max_temp > LIMIT_TEMP_MAX
        || params->max_vr_temp < LIMIT_VR_TEMP_MIN || params->max_vr_temp > LIMIT_VR_TEMP_MAX
        || params->max_power < LIMIT_POWER_MIN || params->max_power > power_cap
        || params->error_target < LIMIT_ERROR_MIN || params->error_target > LIMIT_ERROR_MAX) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(lock, portMAX_DELAY);
    memset(&at, 0, sizeof(at));
    at.params = *params;
    at.params.max_power = clampf(params->max_power, LIMIT_POWER_MIN, power_cap);
    at.orig_freq = (uint16_t) lroundf(nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    at.orig_mv = nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
    at.best_index = -1;
    at.started_us = esp_timer_get_time();
    at.state = STATE_RUNNING;
    strlcpy(at.message, "Starting", sizeof(at.message));
    xSemaphoreGive(lock);

    // If the miner restarts mid-run, AUTOTUNE_recover_after_reboot() puts
    // these back instead of booting on a test point.
    nvs_config_set_u16(NVS_CONFIG_AUTOTUNE_ORIG_FREQ, at.orig_freq);
    nvs_config_set_u16(NVS_CONFIG_AUTOTUNE_ORIG_MV, at.orig_mv);
    nvs_config_set_bool(NVS_CONFIG_AUTOTUNE_ACTIVE, true);

    xTaskNotifyGive(task_handle);
    return ESP_OK;
}

void AUTOTUNE_recover_after_reboot(void)
{
    if (!nvs_config_get_bool(NVS_CONFIG_AUTOTUNE_ACTIVE)) return;

    uint16_t freq = nvs_config_get_u16(NVS_CONFIG_AUTOTUNE_ORIG_FREQ);
    uint16_t mv = nvs_config_get_u16(NVS_CONFIG_AUTOTUNE_ORIG_MV);
    if (freq > 0 && mv > 0) {
        apply_point(freq, mv);
    }
    nvs_config_set_bool(NVS_CONFIG_AUTOTUNE_ACTIVE, false);

    at.state = STATE_ABORTED;
    at.orig_freq = freq;
    at.orig_mv = mv;
    at.best_index = -1;
    snprintf(at.message, sizeof(at.message),
             "The miner restarted during a run. Restored %u MHz / %u mV.", freq, mv);
    ESP_LOGW(TAG, "%s", at.message);
}

void AUTOTUNE_stop(void)
{
    if (AUTOTUNE_is_running()) stop_requested = true;
}

bool AUTOTUNE_is_running(void)
{
    return at.state == STATE_RUNNING;
}

float AUTOTUNE_default_max_power(void)
{
    if (!GLOBAL_STATE) return 25;
    const FamilyConfig * family = &GLOBAL_STATE->DEVICE_CONFIG.family;
    // 5 V boards: what the usual power supply can do. 12 V boards: 90% of the board's limit.
    return family->nominal_voltage > 5 ? roundf(family->max_power * 0.9f) : 25;
}

static const char * state_name(autotune_state_t s)
{
    switch (s) {
        case STATE_RUNNING: return "running";
        case STATE_DONE:    return "done";
        case STATE_STOPPED: return "stopped";
        case STATE_ABORTED: return "aborted";
        default:            return "idle";
    }
}

static cJSON * result_json(const autotune_result_t * r, bool applied)
{
    cJSON * item = cJSON_CreateObject();
    cJSON_AddNumberToObject(item, "frequency", r->freq);
    cJSON_AddNumberToObject(item, "voltage", r->mv);
    cJSON_AddBoolToObject(item, "ok", r->ok);
    if (r->ok) {
        cJSON_AddNumberToObject(item, "hashrate", r->hashrate);
        cJSON_AddNumberToObject(item, "errorPercentage", r->error_pct);
        cJSON_AddNumberToObject(item, "validHashrate", valid_hashrate(r));
        cJSON_AddNumberToObject(item, "power", r->power);
        cJSON_AddNumberToObject(item, "joulesPerTh", joules_per_th(r));
        cJSON_AddNumberToObject(item, "temp", r->temp);
        cJSON_AddNumberToObject(item, "vrTemp", r->vr_temp);
    }
    if (r->note[0]) cJSON_AddStringToObject(item, "note", r->note);
    cJSON_AddBoolToObject(item, "applied", applied);
    return item;
}

cJSON * AUTOTUNE_status_json(void)
{
    if (!lock) lock = xSemaphoreCreateMutex();

    cJSON * root = cJSON_CreateObject();
    if (!root) return NULL;

    xSemaphoreTake(lock, portMAX_DELAY);

    cJSON_AddStringToObject(root, "state", state_name(at.state));
    cJSON_AddStringToObject(root, "message", at.message);
    cJSON_AddNumberToObject(root, "defaultMaxPower", AUTOTUNE_default_max_power());
    cJSON_AddNumberToObject(root, "maxPowerLimit", GLOBAL_STATE ? GLOBAL_STATE->DEVICE_CONFIG.family.max_power : 0);

    if (at.state != STATE_IDLE) {
        cJSON_AddStringToObject(root, "profile", at.params.profile == AUTOTUNE_PROFILE_EFFICIENCY ? "efficiency" : "max");
        cJSON_AddStringToObject(root, "mode", at.params.quick ? "quick" : at.params.from_table ? "saved" : "full");
        cJSON_AddNumberToObject(root, "maxTemp", at.params.max_temp);
        cJSON_AddNumberToObject(root, "maxVrTemp", at.params.max_vr_temp);
        cJSON_AddNumberToObject(root, "maxPower", at.params.max_power);
        cJSON_AddNumberToObject(root, "errorTarget", at.params.error_target);
        cJSON_AddNumberToObject(root, "originalFrequency", at.orig_freq);
        cJSON_AddNumberToObject(root, "originalVoltage", at.orig_mv);
        cJSON_AddNumberToObject(root, "elapsedSeconds", (double) ((esp_timer_get_time() - at.started_us) / 1000000));
    }

    if (at.state == STATE_RUNNING) {
        cJSON_AddNumberToObject(root, "frequency", at.cur_freq);
        cJSON_AddNumberToObject(root, "voltage", at.cur_mv);
        if (at.phase) {
            cJSON_AddStringToObject(root, "phase", at.phase);
            int64_t left = (at.phase_end_us - esp_timer_get_time()) / 1000000;
            cJSON_AddNumberToObject(root, "phaseSecondsLeft", left > 0 ? (double) left : 0);
        }
    }

    // The last full run: always when it was, and its table while this miner has
    // nothing newer to show (after a restart).
    const saved_table_t * table = load_table();
    if (table) {
        cJSON * last = cJSON_AddObjectToObject(root, "lastRun");
        cJSON_AddNumberToObject(last, "time", (double) table->at);
        cJSON_AddStringToObject(last, "profile", table->profile == AUTOTUNE_PROFILE_EFFICIENCY ? "efficiency" : "max");
        cJSON_AddNumberToObject(last, "maxPower", table->max_power);
        if (at.result_count == 0) {
            cJSON * rows = cJSON_AddArrayToObject(last, "results");
            for (int i = 0; i < table->count; i++) cJSON_AddItemToArray(rows, result_json(&table->rows[i], i == table->best));
        }
    }

    cJSON * results = cJSON_AddArrayToObject(root, "results");
    for (int i = 0; i < at.result_count; i++) {
        cJSON_AddItemToArray(results, result_json(&at.results[i], i == at.best_index));
    }

    xSemaphoreGive(lock);
    keep_tuned_json(root);
    return root;
}
