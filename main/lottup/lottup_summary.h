#ifndef LOTTUP_SUMMARY_H_
#define LOTTUP_SUMMARY_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: a daily summary alert with the last 24 hours at a glance:
// average hashrate, time mining, shares, best share, energy, cost and odds.

void lottup_summary_init(GlobalState * global_state);

// Called every few seconds by the Lottup monitor task.
void lottup_summary_tick(void);

// Called for every share the ASIC finds.
void lottup_summary_on_share(double diff);

// Sends the summary right away. Returns false if the clock isn't set yet.
bool lottup_summary_send_now(void);

void lottup_summary_settings_json(cJSON * root);
bool lottup_summary_apply_json(cJSON * root);

#endif /* LOTTUP_SUMMARY_H_ */
