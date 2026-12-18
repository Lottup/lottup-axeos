#ifndef LOTTUP_HISTORY_H_
#define LOTTUP_HISTORY_H_

#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: long-term history. Every 15 minutes the averages of hashrate,
// ASIC error, temperatures, power and fan are stored; 30 days are kept and
// survive restarts (saved on the otherwise unused www flash partition).

void lottup_history_start(GlobalState * global_state);

// Returns the last `hours` of history, downsampled to at most `max_points`.
cJSON * lottup_history_json(uint32_t hours, uint32_t max_points);

#endif /* LOTTUP_HISTORY_H_ */
