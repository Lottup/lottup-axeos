#ifndef LOTTUP_SCHEDULE_H_
#define LOTTUP_SCHEDULE_H_

#include <stdbool.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: run one frequency/voltage point during cheap electricity hours
// and another during the expensive ones. Switches only at the edges of the
// window, so a manual change stays in place until the next switch.

void lottup_schedule_start(GlobalState * global_state);
bool lottup_schedule_enabled(void);

void lottup_schedule_settings_json(cJSON * root);
// Returns false if a value was out of range (nothing is saved in that case).
bool lottup_schedule_apply_json(cJSON * root);

#endif /* LOTTUP_SCHEDULE_H_ */
