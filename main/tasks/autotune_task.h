#ifndef AUTOTUNE_TASK_H_
#define AUTOTUNE_TASK_H_

#include <stdbool.h>
#include "esp_err.h"
#include "cJSON.h"

// Lottup AxeOS: on-device frequency/voltage autotune.
//
// Steps through frequency/core-voltage points, measures hashrate, ASIC error
// rate, temperatures and power, and applies the best point for the chosen
// profile. Limits are checked every second; the original settings are put
// back when a run is stopped or aborted.

typedef enum {
    AUTOTUNE_PROFILE_MAX_HASHRATE = 0,
    AUTOTUNE_PROFILE_EFFICIENCY,
} autotune_profile_t;

typedef struct {
    autotune_profile_t profile;
    float max_temp;      // ASIC, °C
    float max_vr_temp;   // voltage regulator, °C
    float max_power;     // W
    float error_target;  // %
    bool quick;          // start from the current settings instead of from scratch
    bool per_chip;       // boards with several chips: give each chip its own frequency at the end
} autotune_params_t;

void AUTOTUNE_task(void * pvParameters);

// Returns ESP_ERR_INVALID_STATE if a run is already active or the miner is not
// ready, ESP_ERR_INVALID_ARG if a limit is out of range.
esp_err_t AUTOTUNE_start(const autotune_params_t * params);
void AUTOTUNE_stop(void);

// Call early at boot, before the power management task reads the ASIC settings.
void AUTOTUNE_recover_after_reboot(void);
bool AUTOTUNE_is_running(void);
float AUTOTUNE_default_max_power(void);

// Boards with several chips: how far each chip runs above or below the common
// frequency, in MHz, as the last run left it. Fills count entries and returns a
// number that changes whenever the offsets change.
#define AUTOTUNE_MAX_CHIPS 16
uint32_t AUTOTUNE_chip_offsets(float * mhz, int count);

// Small automatic corrections between full runs (heat, ASIC errors).
void AUTOTUNE_set_keep_tuned(bool enabled);

// Caller owns the returned object.
cJSON * AUTOTUNE_status_json(void);

#endif /* AUTOTUNE_TASK_H_ */
