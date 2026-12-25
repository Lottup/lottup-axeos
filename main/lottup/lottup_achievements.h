#ifndef LOTTUP_ACHIEVEMENTS_H_
#define LOTTUP_ACHIEVEMENTS_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: small milestones on the way to a block (best share clubs,
// near misses, uptime, total work, hashrate, efficiency, nights, a finished
// autotune, a halving, the block itself).
// Each one is kept with the date it was reached, with an optional alert.

void lottup_achievements_init(GlobalState * global_state);

// Called every few seconds by the Lottup monitor task.
void lottup_achievements_tick(void);

// Caller owns the returned array.
cJSON * lottup_achievements_json(void);

void lottup_achievements_settings_json(cJSON * root);
bool lottup_achievements_apply_json(cJSON * root);

#endif /* LOTTUP_ACHIEVEMENTS_H_ */
