#ifndef LOTTUP_PAYOUT_H_
#define LOTTUP_PAYOUT_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: payout check. On solo pools, makes sure the block reward in the
// work the pool hands out would actually go to your address, and alerts (and
// optionally pauses mining) if it wouldn't. Shared pools and hashrate markets
// pay the pool by design, so the check stays out of their way.

void lottup_payout_init(GlobalState * global_state);
void lottup_payout_tick(int64_t now_us);

void lottup_payout_settings_json(cJSON * root);
bool lottup_payout_apply_json(cJSON * root);

#endif /* LOTTUP_PAYOUT_H_ */
