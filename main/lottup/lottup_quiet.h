#ifndef LOTTUP_QUIET_H_
#define LOTTUP_QUIET_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: quiet mode. Caps the fan speed (always, or only during set
// hours) and lowers the frequency if the chip gets too warm with the fan
// capped, then puts the frequency back when quiet mode ends.

void lottup_quiet_init(GlobalState * global_state);

// Called every few seconds by the Lottup monitor task.
void lottup_quiet_tick(int64_t now_us);

// Fan cap in percent for the automatic fan control, 100 when quiet mode is off.
// Cheap to call: the fan controller asks ten times a second.
float lottup_quiet_fan_cap(void);

bool lottup_quiet_active(void);

void lottup_quiet_settings_json(cJSON * root);
bool lottup_quiet_apply_json(cJSON * root);

#endif /* LOTTUP_QUIET_H_ */
