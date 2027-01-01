#include <math.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "global_state.h"
#include "nvs_config.h"
#include "vcore.h"
#include "TPS53667.h"
#include "thermal.h"
#include "power.h"
#include "asic.h"
#include "utils.h"
#include "asic_init.h"
#include "asic_reset.h"
#include "driver/uart.h"
#include "lottup_alerts.h"
#include "autotune_task.h"

#define POLL_RATE 100
#define MAX_TEMP 90.0
#define THROTTLE_TEMP 75.0
#define SAFE_TEMP 45.0

#define VOLTAGE_START_THROTTLE 4900
#define VOLTAGE_MIN_THROTTLE 3500
#define VOLTAGE_RANGE (VOLTAGE_START_THROTTLE - VOLTAGE_MIN_THROTTLE)

#define TPS546_THROTTLE_TEMP 105.0
#define TPS546_MAX_TEMP 145.0

#define ASIC_REDUCTION 100.0

// NerdOctaxe safety limits. Its temperature sensors sit on the board, next to
// the parts they watch, so they read lower and later than the silicon.
#define NERDOCTAXE_VR_THROTTLE_TEMP 90.0
#define NERDOCTAXE_SAFE_TEMP 55.0   // its readings include +10 C, so 45 may never come in a warm room
#define GUARD_POWER_RATIO 1.0f      // of the board's max_power: the supplied 216 W supply also feeds the fans
#define GUARD_VR_POLLS 3
#define GUARD_SENSOR_POLLS 20
#define GUARD_POWER_POLLS 30
#define GUARD_FAN_POLLS 100
#define GUARD_METER_POLLS 50
#define GUARD_POWER_MIN 5.0f        // W: less can't be right while hashing
#define GUARD_HASHRATE_MIN 1000.0f  // GH/s
#define GUARD_TEMP_POLLS 10
#define GUARD_TEMP_MARGIN 5.0f      // above the throttle temperatures
#define GUARD_TIMEOUT_US (15 * 1000000LL)

static const char * TAG = "power_management";

void POWER_MANAGEMENT_fault(GlobalState * GLOBAL_STATE, const char * reason)
{
    SystemModule * sys_module = &GLOBAL_STATE->SYSTEM_MODULE;
    if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) TPS53667_lock_off(); // first of all: power off
    if (sys_module->hardware_fault) return; // keep the first cause

    ESP_LOGE(TAG, "Hardware fault: %s. Turning the ASICs off.", reason);
    snprintf(sys_module->hardware_fault_msg, sizeof(sys_module->hardware_fault_msg), "%s", reason);
    sys_module->hardware_fault = true;
    lottup_alerts_send(LOTTUP_ALERT_HIGH, "Mining stopped, hardware fault", reason);
}

// Limits of the board, whatever the settings (or a restored backup) say
static float limit_frequency(GlobalState * GLOBAL_STATE, float frequency)
{
    uint16_t max = GLOBAL_STATE->DEVICE_CONFIG.family.max_frequency_mhz;
    return max && frequency > max ? max : frequency;
}

static uint16_t limit_voltage(GlobalState * GLOBAL_STATE, uint16_t voltage)
{
    uint16_t max = GLOBAL_STATE->DEVICE_CONFIG.family.max_voltage_mv;
    return max && voltage > max ? max : voltage;
}

// Counts consecutive bad polls
static bool lasted(int * count, bool bad, int polls)
{
    *count = bad ? *count + 1 : 0;
    return *count >= polls;
}

// The TPS53667 board draws up to 200 W: anything that takes away the ability to
// see or cool that turns the ASICs off. Takes its own readings, so it doesn't
// depend on the other tasks.
static void check_safety(GlobalState * GLOBAL_STATE)
{
    static int bad_vr, bad_sensor, bad_hot, bad_meter, bad_power, bad_fan;
    PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    char reason[64];

    if (!TPS53667_is_on()) {
        bad_vr = bad_sensor = bad_hot = bad_meter = bad_power = bad_fan = 0;
        return;
    }

    esp_err_t vr = VCORE_check_fault(GLOBAL_STATE);
    if (lasted(&bad_vr, vr != ESP_OK, GUARD_VR_POLLS)) {
        POWER_MANAGEMENT_fault(GLOBAL_STATE, vr == ESP_ERR_INVALID_STATE ? VCORE_get_fault_string(GLOBAL_STATE)
                                                                         : "Regulator doesn't answer");
    }
    if (vr != ESP_OK) return; // on a dead bus every reading takes seconds: decide on this one

    float temp1 = Thermal_get_chip_temp(GLOBAL_STATE);
    float temp2 = Thermal_get_chip_temp2(GLOBAL_STATE);
    float vr_temp = Power_get_vreg_temp(GLOBAL_STATE);
    if (lasted(&bad_sensor, temp1 <= 0 || temp2 <= 0 || vr_temp <= 0, GUARD_SENSOR_POLLS)) {
        POWER_MANAGEMENT_fault(GLOBAL_STATE, "Temperature sensor failed");
    }

    // The power management task cools down and retries before this. It can't
    // while it's starting the ASICs.
    bool hot = temp1 > THROTTLE_TEMP + GUARD_TEMP_MARGIN || temp2 > THROTTLE_TEMP + GUARD_TEMP_MARGIN
            || vr_temp > NERDOCTAXE_VR_THROTTLE_TEMP + GUARD_TEMP_MARGIN;
    if (lasted(&bad_hot, hot, GUARD_TEMP_POLLS)) {
        snprintf(reason, sizeof(reason), "Too hot: ASIC %.0f/%.0f C, regulator %.0f C", temp1, temp2, vr_temp);
        POWER_MANAGEMENT_fault(GLOBAL_STATE, reason);
    }

    // A failed power reading must not pass for "0 W"
    float power = 0;
    esp_err_t meter = TPS53667_read_pin(&power);
    bool no_power = power < GUARD_POWER_MIN && GLOBAL_STATE->SYSTEM_MODULE.current_hashrate > GUARD_HASHRATE_MIN;
    if (lasted(&bad_meter, meter != ESP_OK || no_power, GUARD_METER_POLLS)) {
        POWER_MANAGEMENT_fault(GLOBAL_STATE, "Power reading failed");
    }

    float max_power = GLOBAL_STATE->DEVICE_CONFIG.family.max_power * GUARD_POWER_RATIO;
    if (lasted(&bad_power, power > max_power, GUARD_POWER_POLLS)) {
        snprintf(reason, sizeof(reason), "Power %.0f W is over the %.0f W limit", power, max_power);
        POWER_MANAGEMENT_fault(GLOBAL_STATE, reason);
    }

    // Both fan connectors have to report a turning fan
    uint16_t rpm1 = Thermal_get_fan_speed(&GLOBAL_STATE->DEVICE_CONFIG);
    uint16_t rpm2 = Thermal_get_fan2_speed(&GLOBAL_STATE->DEVICE_CONFIG);
    if (lasted(&bad_fan, pm->fan_perc >= GUARD_FAN_MIN_PERC && (rpm1 == 0 || rpm2 == 0), GUARD_FAN_POLLS)) {
        snprintf(reason, sizeof(reason), "Fan %d stopped", rpm1 == 0 ? 1 : 2);
        POWER_MANAGEMENT_fault(GLOBAL_STATE, reason);
    }
}

static volatile int64_t guard_seen_us;

static void guard_task(void * pvParameters)
{
    while (1) {
        check_safety((GlobalState *) pvParameters);
        guard_seen_us = esp_timer_get_time();
        vTaskDelay(pdMS_TO_TICKS(POLL_RATE));
    }
}

// Watches the watcher: without safety checks the ASICs don't stay on
static void guard_watchdog_cb(void * arg)
{
    if (esp_timer_get_time() - guard_seen_us < GUARD_TIMEOUT_US) return;
    TPS53667_lock_off();
    ESP_LOGE(TAG, "The safety checks hang. ASICs off, restarting.");
    esp_restart();
}

static esp_err_t start_guard(GlobalState * GLOBAL_STATE)
{
    guard_seen_us = esp_timer_get_time();
    if (xTaskCreate(guard_task, "power guard", 4096, (void *) GLOBAL_STATE, 12, NULL) != pdPASS) return ESP_ERR_NO_MEM;

    const esp_timer_create_args_t args = { .callback = guard_watchdog_cb, .name = "power_guard" };
    esp_timer_handle_t timer;
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &timer), TAG, "Failed to create the guard timer");
    return esp_timer_start_periodic(timer, 1000000);
}

static void mining_stop(GlobalState * GLOBAL_STATE)
{
    ESP_LOGI(TAG, "Stopping mining");

    if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        // Cut the power first: winding the frequency down takes seconds and
        // needs working ASICs. This also puts them in reset.
        GLOBAL_STATE->ASIC_initalized = false;
        VCORE_set_voltage(GLOBAL_STATE, 0.0f);
        GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value = 50;
        GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency = 50;
        GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate = 0;
        uart_flush(UART_NUM_1);
        vTaskDelay(pdMS_TO_TICKS(100));
        ESP_LOGI(TAG, "Mining stopped");
        return;
    }

    // Wind frequency down to 50 MHz before cutting power. This also updates
    // the transition tracker so the ramp starts from 50 MHz on next start,
    // rather than the stale pre-reset frequency.
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value = 50;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate = 0;

    ASIC_set_frequency(GLOBAL_STATE);
    ASIC_set_nonce_space(GLOBAL_STATE);

    // Cut ASIC power and hold in reset
    VCORE_set_voltage(GLOBAL_STATE, 0.0f);
    asic_hold_reset_low();

    // Mark uninitialized immediately so tasks stop issuing UART commands
    GLOBAL_STATE->ASIC_initalized = false;

    // Give tasks time to complete any in-progress UART operation
    vTaskDelay(500 / portTICK_PERIOD_MS);

    // Flush any stale data from the UART buffers
    uart_flush(UART_NUM_1);
    vTaskDelay(100 / portTICK_PERIOD_MS);

    ESP_LOGI(TAG, "Mining stopped");
}

static uint8_t mining_start(GlobalState * GLOBAL_STATE)
{
    ESP_LOGI(TAG, "Starting mining");

    // Restore voltage from NVS
    uint16_t voltage = limit_voltage(GLOBAL_STATE, nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE));
    if (VCORE_set_voltage(GLOBAL_STATE, (double) voltage / 1000.0) != ESP_OK && GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        POWER_MANAGEMENT_fault(GLOBAL_STATE, "Setting the core voltage failed");
        return 0;
    }

    // Wait for voltage to stabilize before touching the ASIC
    vTaskDelay(500 / portTICK_PERIOD_MS);

    // Clear any accumulated UART garbage before init
    uart_flush(UART_NUM_1);
    vTaskDelay(100 / portTICK_PERIOD_MS);

    POWER_MANAGEMENT_init_frequency(GLOBAL_STATE);
    // Stabilization delay of 2000ms prevents race conditions where tasks are
    // just starting to use the ASIC while power management tries to change frequency
    uint8_t chip_count = asic_initialize(GLOBAL_STATE, ASIC_INIT_RECOVERY, 2000);

    if (chip_count > 0) {
        ESP_LOGI(TAG, "Mining started successfully (%d chip(s))", chip_count);
    } else {
        ESP_LOGE(TAG, "Mining start failed - ASIC not detected");
        if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
            POWER_MANAGEMENT_fault(GLOBAL_STATE, "Not all ASICs were found");
        }
    }

    return chip_count;
}

static float expected_hashrate(GlobalState * GLOBAL_STATE)
{
    return GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value * GLOBAL_STATE->DEVICE_CONFIG.family.asic.small_core_count * GLOBAL_STATE->DEVICE_CONFIG.family.asic_count / 1000.0;
}

// Boards with several chips: moves every chip to the common frequency plus its
// own offset, in small steps. current holds where each chip is now.
static void set_chip_frequencies(GlobalState * GLOBAL_STATE, const float * offsets, float * current)
{
    PowerManagementModule * power_management = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    int count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    float base = power_management->frequency_value;
    float sum = 0;

    for (int i = 0; i < count && i < AUTOTUNE_MAX_CHIPS; i++) {
        float target = limit_frequency(GLOBAL_STATE, base + offsets[i]);
        while (fabsf(target - current[i]) > 0.01f) {
            float step = fminf(fabsf(target - current[i]), 6.25f);
            current[i] += target > current[i] ? step : -step;
            ASIC_set_chip_frequency(GLOBAL_STATE, i, current[i]);
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        sum += target;
    }
    power_management->expected_hashrate = sum * GLOBAL_STATE->DEVICE_CONFIG.family.asic.small_core_count / 1000.0;
}

void POWER_MANAGEMENT_init_frequency(GlobalState * GLOBAL_STATE)
{
    float frequency = limit_frequency(GLOBAL_STATE, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));

    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value = frequency;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency = 50.0;
    GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate = expected_hashrate(GLOBAL_STATE);
    
    char expected_hashrate_str[16] = {0};
    suffixString(GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate * 1e6, expected_hashrate_str, sizeof(expected_hashrate_str), 0);
    ESP_LOGI(TAG, "ASIC Frequency: %g MHz, Expected hashrate: %sH/s", frequency, expected_hashrate_str);
}

void POWER_MANAGEMENT_task(void * pvParameters)
{
    ESP_LOGI(TAG, "Starting");

    GlobalState * GLOBAL_STATE = (GlobalState *) pvParameters;

    PowerManagementModule * power_management = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    SystemModule * sys_module = &GLOBAL_STATE->SYSTEM_MODULE;

    if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667 && start_guard(GLOBAL_STATE) != ESP_OK) {
        POWER_MANAGEMENT_fault(GLOBAL_STATE, "The safety checks didn't start");
    }

    POWER_MANAGEMENT_init_frequency(GLOBAL_STATE);
    
    float last_asic_frequency = power_management->frequency_value;

    vTaskDelay(500 / portTICK_PERIOD_MS);
    uint16_t last_core_voltage = 0.0;

    uint16_t last_known_asic_voltage = 0;
    float last_known_asic_frequency = 0.0;
    bool is_paused = false;
    const double vr_throttle_temp = GLOBAL_STATE->DEVICE_CONFIG.TPS53667 ? NERDOCTAXE_VR_THROTTLE_TEMP : TPS546_THROTTLE_TEMP;
    const double safe_temp = GLOBAL_STATE->DEVICE_CONFIG.TPS53667 ? NERDOCTAXE_SAFE_TEMP : SAFE_TEMP;

    // Per-chip frequencies (boards with several chips, after an autotune run)
    float chip_frequency[AUTOTUNE_MAX_CHIPS];
    uint32_t chip_generation = 0;
    bool chips_follow = false;   // false: every chip is on the common frequency
    bool chips_used = false;     // a chip has had its own frequency since the start

    while (1) {
        if (GLOBAL_STATE->SELF_TEST_MODULE.is_finished) {
            ESP_LOGI(TAG, "Stopped");
            vTaskDelete(NULL);
            return;
        }

        power_management->voltage = Power_get_input_voltage(GLOBAL_STATE);
        Power_get_output(GLOBAL_STATE, &power_management->power, &power_management->current);
        power_management->core_voltage = VCORE_get_voltage_mv(GLOBAL_STATE);

        power_management->chip_temp_avg = Thermal_get_chip_temp(GLOBAL_STATE);
        power_management->chip_temp2_avg = Thermal_get_chip_temp2(GLOBAL_STATE);

        power_management->vr_temp = Power_get_vreg_temp(GLOBAL_STATE);
        // User pause, hardware fault, or all pools unreachable
        bool wants_stop = sys_module->mining_paused || sys_module->hardware_fault || sys_module->pools_unavailable;
        if (wants_stop && !is_paused) {
            mining_stop(GLOBAL_STATE);
            is_paused = true;
        } else if (!wants_stop && is_paused) {
            mining_start(GLOBAL_STATE);
            is_paused = false;
        }

        // If we've paused or have a hardware fault, skip doing anything else
        if (is_paused || sys_module->hardware_fault) {
            vTaskDelay(POLL_RATE / portTICK_PERIOD_MS);
            continue;
        }

        bool asic_overheat =
            power_management->chip_temp_avg > THROTTLE_TEMP
            || power_management->chip_temp2_avg > THROTTLE_TEMP;

        if ((power_management->vr_temp > vr_throttle_temp || asic_overheat) && (power_management->frequency_value > 50 || power_management->voltage > 1000)) {
            if (power_management->chip_temp2_avg > 0) {
                ESP_LOGE(TAG, "OVERHEAT! VR: %fC ASIC1: %fC ASIC2: %fC", power_management->vr_temp, power_management->chip_temp_avg, power_management->chip_temp2_avg);
            } else {
                ESP_LOGE(TAG, "OVERHEAT! VR: %fC ASIC: %fC", power_management->vr_temp, power_management->chip_temp_avg);
            }

            last_known_asic_voltage = limit_voltage(GLOBAL_STATE, nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE));
            last_known_asic_frequency = limit_frequency(GLOBAL_STATE, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
            nvs_config_set_bool(NVS_CONFIG_AUTO_FAN_SPEED, false);
            nvs_config_set_u16(NVS_CONFIG_MANUAL_FAN_SPEED, 100);
            nvs_config_set_bool(NVS_CONFIG_OVERHEAT_MODE, true);
            ESP_LOGW(TAG, "Entering safe mode due to overheat condition. System operation halted.");
            mining_stop(GLOBAL_STATE);
            
            // Note: ASIC temperature readings are invalid when ASIC is powered down (returns -1)
            // For 600-series boards that use ASIC thermal diode, we rely on VR temp and fixed cooling time
            // For boards with EMC internal temp sensor, readings remain valid
            bool asic_temp_valid = GLOBAL_STATE->DEVICE_CONFIG.emc_internal_temp || GLOBAL_STATE->DEVICE_CONFIG.TPS53667;
            int cooling_cycles = 0;
            const int MIN_COOLING_CYCLES = 6; // Minimum 30 seconds cooling
            
            while (cooling_cycles < MIN_COOLING_CYCLES || power_management->vr_temp > vr_throttle_temp - 10) {
                vTaskDelay(5000 / portTICK_PERIOD_MS); // Wait 5 seconds
                cooling_cycles++;
                
                power_management->vr_temp = Power_get_vreg_temp(GLOBAL_STATE);
                
                // Only check ASIC temps if they're valid (not using ASIC thermal diode)
                if (asic_temp_valid) {
                    power_management->chip_temp_avg = Thermal_get_chip_temp(GLOBAL_STATE);
                    power_management->chip_temp2_avg = Thermal_get_chip_temp2(GLOBAL_STATE);
                    ESP_LOGW(TAG, "Safe mode active (cycle %d) - VR: %.1f°C ASIC1: %.1f°C ASIC2: %.1f°C",
                             cooling_cycles, power_management->vr_temp, power_management->chip_temp_avg, power_management->chip_temp2_avg);
                    
                    // Continue if ASIC temps still too high
                    if (power_management->chip_temp_avg > safe_temp || power_management->chip_temp2_avg > safe_temp) {
                        cooling_cycles = 0; // Reset cycle count if still hot
                    }
                } else {
                    // For boards using ASIC thermal diode (600 series), rely on VR temp and time
                    ESP_LOGW(TAG, "Safe mode active (cycle %d/%d) - VR: %.1f°C (ASIC temps unavailable while powered down)",
                             cooling_cycles, MIN_COOLING_CYCLES, power_management->vr_temp);
                }
            }
            ESP_LOGI(TAG, "Temperature normalized after %d cooling cycles. Reinitializing ASIC...", cooling_cycles);
            
            uint16_t reduced_voltage = last_known_asic_voltage > ASIC_REDUCTION ? last_known_asic_voltage - ASIC_REDUCTION : 1000;
            float reduced_asic_frequency = last_known_asic_frequency > ASIC_REDUCTION ? last_known_asic_frequency - ASIC_REDUCTION : 400.0;
            
            nvs_config_set_u16(NVS_CONFIG_ASIC_VOLTAGE, reduced_voltage);
            nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, reduced_asic_frequency);
            
            ESP_LOGI(TAG, "Restoring at reduced settings: %umV (was %umV), %.0f MHz (was %.0f MHz)",
                     reduced_voltage, last_known_asic_voltage, reduced_asic_frequency, last_known_asic_frequency);

            if (GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
                if (power_management->chip_temp_avg <= 0 || power_management->chip_temp2_avg <= 0 || power_management->vr_temp <= 0) {
                    POWER_MANAGEMENT_fault(GLOBAL_STATE, "Temperature sensor failed");
                }
                if (sys_module->hardware_fault || sys_module->mining_paused) {
                    // Stay off. After a pause the loop starts mining at the reduced settings.
                    nvs_config_set_bool(NVS_CONFIG_OVERHEAT_MODE, false);
                    continue;
                }
            }

            uint8_t chip_count = mining_start(GLOBAL_STATE);

            if (chip_count > 0) {
                // Frequency reduction will now be applied by normal power management loop
                nvs_config_set_bool(NVS_CONFIG_OVERHEAT_MODE, false);
                ESP_LOGI(TAG, "Resuming normal operation. Reduced frequency (%.0f MHz) will be applied automatically.", reduced_asic_frequency);
            }
            if (sys_module->hardware_fault) {
                continue; // the restart failed: don't set the voltage again
            }
        }

        uint16_t core_voltage = GLOBAL_STATE->SELF_TEST_MODULE.is_active
                                 ? GLOBAL_STATE->DEVICE_CONFIG.family.asic.default_voltage_mv
                                 : nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE);
        float asic_frequency = GLOBAL_STATE->SELF_TEST_MODULE.is_active
                                 ? GLOBAL_STATE-> DEVICE_CONFIG.family.asic.default_frequency_mhz
                                 : nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY);

        core_voltage = limit_voltage(GLOBAL_STATE, core_voltage);
        asic_frequency = limit_frequency(GLOBAL_STATE, asic_frequency);

        if (core_voltage != last_core_voltage) {
            ESP_LOGI(TAG, "setting new vcore voltage to %umV", core_voltage);
            if (VCORE_set_voltage(GLOBAL_STATE, (double) core_voltage / 1000.0) != ESP_OK && GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
                POWER_MANAGEMENT_fault(GLOBAL_STATE, "Setting the core voltage failed");
                continue;
            }
            last_core_voltage = core_voltage;
        }

        if (asic_frequency != last_asic_frequency) {
            ESP_LOGI(TAG, "New ASIC frequency requested: %g MHz (current: %g MHz)", asic_frequency, last_asic_frequency);
            
            power_management->frequency_value = asic_frequency;
            power_management->expected_hashrate = expected_hashrate(GLOBAL_STATE);

            ASIC_set_frequency(GLOBAL_STATE);
            ASIC_set_nonce_space(GLOBAL_STATE);
            
            last_asic_frequency = asic_frequency;
            chips_follow = false;
        }

        if (!GLOBAL_STATE->ASIC_initalized) {
            chips_follow = false;   // a restart of the chips puts them all on the common frequency
        } else if (ASIC_has_chip_frequency(GLOBAL_STATE) && !GLOBAL_STATE->SELF_TEST_MODULE.is_active
                   && power_management->frequency_value > 50) {
            float offsets[AUTOTUNE_MAX_CHIPS];
            uint32_t generation = AUTOTUNE_chip_offsets(offsets, AUTOTUNE_MAX_CHIPS);
            if (!chips_follow || generation != chip_generation) {
                bool any = false;
                for (int i = 0; i < GLOBAL_STATE->DEVICE_CONFIG.family.asic_count && i < AUTOTUNE_MAX_CHIPS; i++) {
                    if (!chips_follow) chip_frequency[i] = power_management->frequency_value;
                    if (offsets[i] != 0) any = true;
                }
                // A board that never used this gets no per-chip commands at all
                if (any || chips_used) {
                    chips_used = true;
                    set_chip_frequencies(GLOBAL_STATE, offsets, chip_frequency);
                }
                chips_follow = true;
                chip_generation = generation;
            }
        }

        // Check for changing of overheat mode
        bool new_overheat_mode = nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE);
        
        if (new_overheat_mode != sys_module->overheat_mode) {
            sys_module->overheat_mode = new_overheat_mode;
            ESP_LOGI(TAG, "Overheat mode updated to: %d", sys_module->overheat_mode);
        }

        if (!GLOBAL_STATE->DEVICE_CONFIG.TPS53667) { // has its own task: check_safety()
            VCORE_check_fault(GLOBAL_STATE);
        }

        // looper:
        vTaskDelay(POLL_RATE / portTICK_PERIOD_MS);
    }
}
