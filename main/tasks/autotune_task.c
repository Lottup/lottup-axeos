#include <math.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "asic.h"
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
#define KT_KEY_CHIPS  "kt_chips"   // per-chip steps, like "0,1,-2,0"
#define KT_KEY_CHIPS_TOP "kt_chips_top"   // the tuned steps: what autotune found, or a trial Keep tuned kept

// Per-chip frequency: after the common point is found, each chip moves a few
// small steps up or down on its own.
#define CHIP_STEP_MHZ      6.25f
#define CHIP_MAX_STEPS     4       // at most 25 MHz away from the common frequency
#define KT_CHIP_LOW_STEPS  8       // Keep tuned may take a chip with many errors this far down: 50 MHz
#define CHIP_ROUNDS        6

// Bounds for user-supplied limits. The power management task already throttles
// at 75 °C (ASIC) and 105 °C (VR); the autotune always stays below that.
#define LIMIT_TEMP_MIN     45.0f
#define LIMIT_TEMP_MAX     70.0f
#define LIMIT_VR_TEMP_MIN  50.0f
#define LIMIT_VR_TEMP_MAX  90.0f
#define LIMIT_POWER_MIN    5.0f
#define MIN_INPUT_MV 11400   // 12 V boards: 5% under nominal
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
    int8_t orig_chips[AUTOTUNE_MAX_CHIPS];
} autotune_t;

// What each chip did during one measurement
typedef struct {
    double hashrate[AUTOTUNE_MAX_CHIPS];
    double errors[AUTOTUNE_MAX_CHIPS];
} chip_samples_t;

static GlobalState * GLOBAL_STATE;
static TaskHandle_t task_handle;
static SemaphoreHandle_t lock;
static autotune_t at;
static volatile bool stop_requested;
static chip_samples_t * chip_samples;   // set while a measurement also counts per chip

static int8_t chip_steps[AUTOTUNE_MAX_CHIPS];
static uint32_t chip_generation;
static bool chips_loaded;

static int chip_count(void)
{
    int count = GLOBAL_STATE ? GLOBAL_STATE->DEVICE_CONFIG.family.asic_count : 0;
    return count > AUTOTUNE_MAX_CHIPS ? AUTOTUNE_MAX_CHIPS : count;
}

static void load_chips(void)
{
    if (chips_loaded) return;
    chips_loaded = true;
    char saved[80];
    if (!lottup_config_get_str(KT_KEY_CHIPS, saved, sizeof(saved), "")) return;
    const char * p = saved;
    for (int i = 0; i < AUTOTUNE_MAX_CHIPS && *p; i++) {
        long steps = strtol(p, (char **) &p, 10);
        if (steps < -KT_CHIP_LOW_STEPS || steps > CHIP_MAX_STEPS) steps = 0;
        chip_steps[i] = (int8_t) steps;
        if (steps) chip_generation = 1;
        if (*p == ',') p++;
    }
}

// `tuned`: these become the tuned steps of the chips (from autotune, or from a
// trial Keep tuned kept). A step down for errors, or a trial, leaves them alone.
static void store_chips(const int8_t * steps, bool tuned)
{
    if (!GLOBAL_STATE || !ASIC_has_chip_frequency(GLOBAL_STATE)) return;
    load_chips();
    char saved[80] = "";
    size_t len = 0;
    for (int i = 0; i < AUTOTUNE_MAX_CHIPS; i++) {
        chip_steps[i] = steps ? steps[i] : 0;
        if (i < chip_count()) len += snprintf(saved + len, sizeof(saved) - len, i ? ",%d" : "%d", chip_steps[i]);
    }
    lottup_config_set_str(KT_KEY_CHIPS, saved);
    if (tuned) lottup_config_set_str(KT_KEY_CHIPS_TOP, saved);
    chip_generation++;
}

static void set_chips(const int8_t * steps)
{
    store_chips(steps, true);
}

uint32_t AUTOTUNE_chip_offsets(float * mhz, int count)
{
    load_chips();
    for (int i = 0; i < count; i++) {
        mhz[i] = i < AUTOTUNE_MAX_CHIPS ? chip_steps[i] * CHIP_STEP_MHZ : 0;
    }
    return chip_generation;
}

static void sample_chips(chip_samples_t * samples)
{
    HashrateMonitorModule * monitor = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;
    if (!monitor->is_initialized) return;
    pthread_mutex_lock(&monitor->lock);
    for (int i = 0; i < chip_count(); i++) {
        samples->hashrate[i] += monitor->total_measurement[i].hashrate;
        samples->errors[i] += monitor->error_measurement[i].hashrate;
    }
    pthread_mutex_unlock(&monitor->lock);
}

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
    } else if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667 && pm->power <= 0) {
        snprintf(buf, len, "invalid power reading");
    } else if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667 && pm->voltage < MIN_INPUT_MV) {
        snprintf(buf, len, "input %.1f V, power supply too weak", pm->voltage / 1000.0f);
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
                    if (chip_samples) sample_chips(chip_samples);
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
    chip_samples = NULL;
    if (restore) {
        apply_point(at.orig_freq, at.orig_mv);
        set_chips(at.orig_chips);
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

static bool better(const autotune_result_t * a, const autotune_result_t * b)
{
    return at.params.profile == AUTOTUNE_PROFILE_EFFICIENCY ? joules_per_th(a) < joules_per_th(b)
                                                           : valid_hashrate(a) > valid_hashrate(b);
}

// Gives each chip its own frequency around the point the run settled on: a chip
// that makes too many errors goes a step down, one with room to spare a step up.
// first holds what the chips did during the confirmation, or is NULL.
// Returns false if the run has ended (stopped or aborted).
static bool tune_chips(const autotune_result_t * point, uint16_t freq_hi, const chip_samples_t * first)
{
    static chip_samples_t samples;
    int8_t steps[AUTOTUNE_MAX_CHIPS] = {0};
    int8_t before[AUTOTUNE_MAX_CHIPS] = {0};
    bool no_higher[AUTOTUNE_MAX_CHIPS] = {false};
    int count = chip_count();
    float start_valid = valid_hashrate(point);
    float last_valid = start_valid;

    for (int round = 0; round < CHIP_ROUNDS; round++) {
        if (round == 0 && first) {
            samples = *first;
        } else {
            memset(&samples, 0, sizeof(samples));
            chip_samples = &samples;
            step_outcome_t outcome;
            int idx;
            bool going = extra_point(point->freq, point->mv, MEASURE_S, "chip tuning", &idx, &outcome);
            chip_samples = NULL;
            if (!going) return false;
            if (outcome != STEP_OK || idx < 0) {
                // A limit was reached (or the table is full): take back the last steps up
                for (int i = 0; i < count; i++) {
                    if (steps[i] > before[i]) steps[i] = before[i];
                }
                set_chips(steps);
                break;
            }
            last_valid = valid_hashrate(&at.results[idx]);
        }

        bool moved = false;
        bool last_round = round == CHIP_ROUNDS - 1;
        memcpy(before, steps, sizeof(before));
        for (int i = 0; i < count; i++) {
            if (samples.hashrate[i] <= 0) continue;
            float error_pct = (float) (samples.errors[i] / samples.hashrate[i] * 100.0);
            ESP_LOGI(TAG, "Chip %d at %+d steps: error %.2f%%", i, steps[i], error_pct);
            if (error_pct > at.params.error_target) {
                no_higher[i] = true;
                if (steps[i] > -CHIP_MAX_STEPS) {
                    steps[i]--;
                    moved = true;
                }
            } else if (!last_round && !no_higher[i] && error_pct < at.params.error_target / 2 && steps[i] < CHIP_MAX_STEPS
                       && point->freq + (steps[i] + 1) * CHIP_STEP_MHZ <= freq_hi) {
                steps[i]++;
                moved = true;
            }
        }
        if (!moved) break;
        set_chips(steps);
    }

    if (last_valid < start_valid * 0.99f) {
        ESP_LOGI(TAG, "Per-chip frequencies gave %.0f GH/s against %.0f GH/s: not kept", last_valid, start_valid);
        set_chips(NULL);
    }
    return true;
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
    static chip_samples_t confirmation;
    bool per_chip = at.params.per_chip && ASIC_has_chip_frequency(GLOBAL_STATE);
    memset(&confirmation, 0, sizeof(confirmation));
    set_message("Confirming the best point with a longer measurement");
    chip_samples = per_chip ? &confirmation : NULL;
    bool going = extra_point(at.results[best].freq, at.results[best].mv, CONFIRM_S, "confirmation", &idx, &outcome);
    chip_samples = NULL;
    if (!going) return;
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
    if (per_chip && !tune_chips(b, freq_hi, confirmed ? &confirmation : NULL)) return;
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
    char last_action[160];
    chip_samples_t chips;                      // each chip over the window
    uint8_t chip_bad[AUTOTUNE_MAX_CHIPS];      // evaluations in a row with many errors
} kt;

static void kt_reset_window(void)
{
    kt.ticks = kt.samples = 0;
    kt.temp = kt.vr = kt.power = kt.err = kt.fan = 0;
    memset(&kt.chips, 0, sizeof(kt.chips));
}

// ---------------------------------------------------------------------------
// Boards with a frequency per chip. Two things happen here.
//
// 1. A chip far over the error target (twice it, for two checks) goes a step
//    down at once.
// 2. Otherwise Keep tuned tries: the chip with the most errors over the target
//    a step down, and, with the power that frees, the cleanest chip a step up.
//    It then measures, and keeps the change only when the chips together make
//    more valid hashes than before. A refused change is not tried again for
//    half a day. This is what finds each chip's own best frequency over time.
//
// A step is 6.25 MHz, about 0.9% of a chip's hashrate, so a step down pays
// when it takes more than that off the chip's errors.
// ---------------------------------------------------------------------------

#define KT_TRIAL_BEFORE   3        // checks of history before a trial: half an hour
#define KT_TRIAL_SETTLE   1        // checks to let the temperature settle after the change
#define KT_TRIAL_MEASURE  3        // checks to measure the result
#define KT_TRIAL_GAIN     0.003f   // kept when it adds this share of a chip's valid hashrate
#define KT_TRIAL_BLOCK    72       // checks (12 hours) before a refused direction is tried again
#define KT_TRIAL_CLEAN    3.0f     // clean enough to try faster: under the target divided by this
#define KT_POWER_ROOM_W   1.5f     // a step up on its own needs this much room under the power limit

static struct {
    chip_samples_t before[KT_TRIAL_BEFORE];   // the last checks, newest overwrites oldest
    int before_count;
    bool active;
    int8_t down, up;                 // the chips on trial, -1 for none
    uint8_t evals;
    chip_samples_t after;
    float error_down, error_up;      // error share before the trial
    uint32_t generation;             // of the chip steps, to notice somebody else changing them
    uint8_t block_down[AUTOTUNE_MAX_CHIPS];
    uint8_t block_up[AUTOTUNE_MAX_CHIPS];
} kc;

static float chip_error(const chip_samples_t * s, int chip)
{
    return s->hashrate[chip] > 0 ? (float) (s->errors[chip] / s->hashrate[chip]) : 0;
}

static float chip_error_before(int chip)
{
    chip_samples_t sum = { 0 };
    for (int i = 0; i < KT_TRIAL_BEFORE; i++) {
        sum.hashrate[chip] += kc.before[i].hashrate[chip];
        sum.errors[chip] += kc.before[i].errors[chip];
    }
    return chip_error(&sum, chip);
}

// Ends a trial without a verdict (a pause, new settings, the miner running
// hot): the steps go back to what they were, unless somebody else set them.
static void kt_chips_forget(void)
{
    if (kc.active && kc.generation == chip_generation) {
        int8_t steps[AUTOTUNE_MAX_CHIPS];
        load_chips();
        memcpy(steps, chip_steps, sizeof(steps));
        if (kc.down >= 0) steps[kc.down]++;
        if (kc.up >= 0) steps[kc.up]--;
        store_chips(steps, false);
    }
    kc.active = false;
    kc.before_count = 0;
}

static void kt_chips_say(const char * text, bool alert)
{
    snprintf(kt.last_action, sizeof(kt.last_action), "%s", text);
    ESP_LOGI(TAG, "Keep tuned: %s", kt.last_action);
    if (alert && lottup_alerts_autotune_enabled()) lottup_alerts_send(LOTTUP_ALERT_INFO, "Keep tuned", kt.last_action);
}

// The share of one chip's valid hashrate a trial won (or lost, when negative).
// A chip's hashrate follows its frequency; what counts is what is left after errors.
static float kt_trial_gain(float freq_mhz, const int8_t * steps, int down, int up, float before_down, float after_down, float before_up, float after_up)
{
    float gain = 0;
    if (down >= 0) {
        float now = freq_mhz + steps[down] * CHIP_STEP_MHZ, was = now + CHIP_STEP_MHZ;
        gain += (now * (1 - after_down) - was * (1 - before_down)) / was;
    }
    if (up >= 0) {
        float now = freq_mhz + steps[up] * CHIP_STEP_MHZ, was = now - CHIP_STEP_MHZ;
        gain += (now * (1 - after_up) - was * (1 - before_up)) / was;
    }
    return gain;
}

// Returns true when single chips are the problem, so the common voltage is left alone.
static bool kt_tune_chips(const chip_samples_t * window, float target, bool headroom, float power_room, uint16_t freq)
{
    int count = chip_count();
    int8_t steps[AUTOTUNE_MAX_CHIPS];
    float error_pct[AUTOTUNE_MAX_CHIPS];
    char what[160] = "";
    size_t len = 0;
    load_chips();
    memcpy(steps, chip_steps, sizeof(steps));

    int bad = 0;
    for (int i = 0; i < count; i++) {
        error_pct[i] = chip_error(window, i) * 100;
        if (error_pct[i] > target * 2) bad++;
        if (kc.block_down[i]) kc.block_down[i]--;
        if (kc.block_up[i]) kc.block_up[i]--;
    }
    // More than half of the chips: that is the voltage or the heat, not the chips.
    bool single_chips = bad > 0 && bad * 2 <= count;

    // 1. Far over the target: down, without a trial
    bool stuck = false;
    for (int i = 0; i < count; i++) {
        if (single_chips && error_pct[i] > target * 2) {
            if (kt.chip_bad[i] < 200) kt.chip_bad[i]++;
            if (steps[i] <= -KT_CHIP_LOW_STEPS) {
                // At its lowest step and still many errors: this cannot be solved per chip
                stuck = true;
                if (kt.chip_bad[i] == 2) {
                    char text[160];
                    snprintf(text, sizeof(text), "Chip %d: %.1f%% errors at its lowest step (%g MHz). Run autotune again", i + 1, error_pct[i], freq + steps[i] * CHIP_STEP_MHZ);
                    kt_chips_say(text, true);
                }
            } else if (kt.chip_bad[i] >= 2) {
                kt.chip_bad[i] = 0;
                steps[i]--;
                if (len < sizeof(what)) len += snprintf(what + len, sizeof(what) - len, "%schip %d down to %g MHz (%.1f%% errors)", len ? ", " : "", i + 1, freq + steps[i] * CHIP_STEP_MHZ, error_pct[i]);
            }
        } else {
            kt.chip_bad[i] = 0;
        }
    }
    if (stuck) single_chips = false;   // the common voltage may act
    if (what[0]) {
        kc.active = false;       // whatever was on trial stays as it is
        kc.before_count = 0;
        store_chips(steps, false);
        what[0] = (char) toupper((unsigned char) what[0]);
        kt_chips_say(what, true);
        return single_chips;
    }

    // 2. A trial is running: wait, measure, judge
    if (kc.active) {
        if (kc.generation != chip_generation) {   // an autotune run or the owner set the chips
            kc.active = false;
            kc.before_count = 0;
            return single_chips;
        }
        if (++kc.evals > KT_TRIAL_SETTLE) {
            for (int i = 0; i < count; i++) {
                kc.after.hashrate[i] += window->hashrate[i];
                kc.after.errors[i] += window->errors[i];
            }
        }
        if (kc.evals < KT_TRIAL_SETTLE + KT_TRIAL_MEASURE) return single_chips;

        float after_down = kc.down >= 0 ? chip_error(&kc.after, kc.down) : 0, after_up = kc.up >= 0 ? chip_error(&kc.after, kc.up) : 0;
        float gain = kt_trial_gain(freq, steps, kc.down, kc.up, kc.error_down, after_down, kc.error_up, after_up);
        bool keep = gain >= KT_TRIAL_GAIN;
        char text[160] = "";
        len = 0;
        if (kc.down >= 0) {
            len += snprintf(text, sizeof(text), "Chip %d down to %g MHz (errors %.1f%% to %.1f%%)", kc.down + 1, freq + steps[kc.down] * CHIP_STEP_MHZ,
                            kc.error_down * 100, after_down * 100);
        }
        if (kc.up >= 0 && len < sizeof(text)) {
            len += snprintf(text + len, sizeof(text) - len, "%s %d up to %g MHz (errors %.1f%% to %.1f%%)", len ? ", chip" : "Chip", kc.up + 1,
                            freq + steps[kc.up] * CHIP_STEP_MHZ, kc.error_up * 100, after_up * 100);
        }
        if (len < sizeof(text)) snprintf(text + len, sizeof(text) - len, keep ? ": kept" : ": undone");
        if (keep) {
            store_chips(steps, true);   // from here on this is the tuned setting of the chips
        } else {
            if (kc.down >= 0) {
                steps[kc.down]++;
                kc.block_down[kc.down] = KT_TRIAL_BLOCK;
            }
            if (kc.up >= 0) {
                steps[kc.up]--;
                kc.block_up[kc.up] = KT_TRIAL_BLOCK;
            }
            store_chips(steps, false);
        }
        kt_chips_say(text, keep);
        kc.active = false;
        kc.before_count = 0;
        return single_chips;
    }

    // 3. Half an hour of history first
    kc.before[kc.before_count % KT_TRIAL_BEFORE] = *window;
    if (++kc.before_count < KT_TRIAL_BEFORE) return single_chips;

    // 4. Pick what to try: the worst chip over the target down, the cleanest chip up
    int down = -1, up = -1;
    float worst = target / 100, cleanest = target / 100 / KT_TRIAL_CLEAN;
    for (int i = 0; i < count; i++) {
        if (window->hashrate[i] <= 0) continue;
        float e = chip_error_before(i);
        if (e > worst && steps[i] > -CHIP_MAX_STEPS && !kc.block_down[i]) {
            worst = e;
            down = i;
        }
        if (e < cleanest && steps[i] < CHIP_MAX_STEPS && !kc.block_up[i] && headroom) {
            cleanest = e;
            up = i;
        }
    }
    // A step up alone needs power to spare; next to a step down it uses what that frees.
    if (down < 0 && power_room < KT_POWER_ROOM_W) up = -1;
    if (down < 0 && up < 0) return single_chips;

    kc.error_down = down >= 0 ? chip_error_before(down) : 0;
    kc.error_up = up >= 0 ? chip_error_before(up) : 0;
    if (down >= 0) steps[down]--;
    if (up >= 0) steps[up]++;
    store_chips(steps, false);
    kc.active = true;
    kc.down = (int8_t) down;
    kc.up = (int8_t) up;
    kc.evals = 0;
    memset(&kc.after, 0, sizeof(kc.after));
    kc.generation = chip_generation;

    char text[160];
    float f_down = down >= 0 ? freq + steps[down] * CHIP_STEP_MHZ : 0, f_up = up >= 0 ? freq + steps[up] * CHIP_STEP_MHZ : 0;
    if (down >= 0 && up >= 0) snprintf(text, sizeof(text), "Trying chip %d down to %g MHz and chip %d up to %g MHz", down + 1, f_down, up + 1, f_up);
    else if (down >= 0) snprintf(text, sizeof(text), "Trying chip %d down to %g MHz", down + 1, f_down);
    else snprintf(text, sizeof(text), "Trying chip %d up to %g MHz", up + 1, f_up);
    kt_chips_say(text, false);
    return single_chips;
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
        kt_chips_forget();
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
        kt_chips_forget();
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
    bool per_chip = ASIC_has_chip_frequency(GLOBAL_STATE);
    if (per_chip) sample_chips(&kt.chips);
    if (++kt.ticks * KT_TICK_S < KT_EVALUATE_S) return;

    float temp = kt.temp / kt.samples, vr = kt.vr / kt.samples, power = kt.power / kt.samples, err = kt.err / kt.samples;
    float fan = kt.fan / kt.samples;
    chip_samples_t chips = kt.chips;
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
        if (kc.active) {
            // A trial may be what tipped it over: undo that first, and look again in ten minutes
            kt_chips_forget();
            return;
        }
        kc.before_count = 0;
        if (cur_freq - FREQUENCY_STEP_MHZ >= freq_lo) {
            snprintf(why, sizeof(why), "Running hot (ASIC %.0f C, VR %.0f C, fan %.0f%%, %.1f W)", temp, vr, fan, power);
            kt_set(cur_freq - FREQUENCY_STEP_MHZ, cur_mv, why);
        }
        return;
    }

    bool headroom = temp < max_temp - 1 && vr < max_vr - 8 && fan < 80 && power < max_power - 1;
    bool single_chips = per_chip && kt_tune_chips(&chips, target, headroom, max_power - power, cur_freq);

    if (err > target * 2 && !single_chips) {
        if (++kt.high_err_evals >= 2 && cur_mv + VOLTAGE_STEP_MV <= mv_hi && cur_mv + VOLTAGE_STEP_MV <= tuned_mv + KT_EXTRA_MV
            && power < max_power - 1) {
            kt.high_err_evals = 0;
            snprintf(why, sizeof(why), "ASIC errors up to %.1f%%", err);
            kt_set(cur_freq, cur_mv + VOLTAGE_STEP_MV, why);
        }
    } else {
        kt.high_err_evals = 0;
    }

    if (cur_freq < tuned_freq && headroom) {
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
    cJSON_AddNumberToObject(k, "errorTarget", lottup_config_get_float(KT_KEY_ERR, 3));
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
            kc.active = false;      // the run set the chips itself
            kc.before_count = 0;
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
    load_chips();
    memcpy(at.orig_chips, chip_steps, sizeof(at.orig_chips));
    at.started_us = esp_timer_get_time();
    at.state = STATE_RUNNING;
    strlcpy(at.message, "Starting", sizeof(at.message));
    xSemaphoreGive(lock);

    // If the miner restarts mid-run, AUTOTUNE_recover_after_reboot() puts
    // these back instead of booting on a test point.
    nvs_config_set_u16(NVS_CONFIG_AUTOTUNE_ORIG_FREQ, at.orig_freq);
    nvs_config_set_u16(NVS_CONFIG_AUTOTUNE_ORIG_MV, at.orig_mv);
    nvs_config_set_bool(NVS_CONFIG_AUTOTUNE_ACTIVE, true);

    // Every run measures with all chips on the common frequency
    if (ASIC_has_chip_frequency(GLOBAL_STATE)) set_chips(NULL);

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
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        // Depends on the power supply: the limit of the last finished run, or a careful start
        return clampf(lottup_config_get_float(KT_KEY_POWER, 160), LIMIT_POWER_MIN, family->max_power);
    }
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
    if (GLOBAL_STATE && ASIC_has_chip_frequency(GLOBAL_STATE)) {
        float offsets[AUTOTUNE_MAX_CHIPS];
        AUTOTUNE_chip_offsets(offsets, AUTOTUNE_MAX_CHIPS);
        cJSON * chips = cJSON_AddArrayToObject(root, "chipOffsets");
        for (int i = 0; i < chip_count(); i++) {
            cJSON_AddItemToArray(chips, cJSON_CreateNumber(offsets[i]));
        }
    }

    if (at.state != STATE_IDLE) {
        cJSON_AddStringToObject(root, "profile", at.params.profile == AUTOTUNE_PROFILE_EFFICIENCY ? "efficiency" : "max");
        cJSON_AddStringToObject(root, "mode", at.params.quick ? "quick" : "full");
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

    cJSON * results = cJSON_AddArrayToObject(root, "results");
    for (int i = 0; i < at.result_count; i++) {
        const autotune_result_t * r = &at.results[i];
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
        cJSON_AddBoolToObject(item, "applied", i == at.best_index);
        cJSON_AddItemToArray(results, item);
    }

    xSemaphoreGive(lock);
    keep_tuned_json(root);
    return root;
}
