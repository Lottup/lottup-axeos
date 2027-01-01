#ifndef LOTTUP_HEALTH_H_
#define LOTTUP_HEALTH_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: hardware health. Warns before things fail: a fan that stops
// spinning, a power supply that sags, or a Wi-Fi signal that keeps dropping.

void lottup_health_init(GlobalState * global_state);
void lottup_health_tick(int64_t now_us);

// Forget the cooling baseline, e.g. after cleaning the heatsink.
void lottup_health_reset_cooling(void);

// The most the miner may draw from its power supply: 80% of the
// rating the owner entered, or 0 when no rating was entered.
float lottup_health_power_cap(void);

void lottup_health_settings_json(cJSON * root);
bool lottup_health_apply_json(cJSON * root);

#endif /* LOTTUP_HEALTH_H_ */
