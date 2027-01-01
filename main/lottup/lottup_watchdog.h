#ifndef LOTTUP_WATCHDOG_H_
#define LOTTUP_WATCHDOG_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: hashrate watchdog. Notices when the miner keeps hashing well
// below what its frequency should give, or stops getting shares accepted, and
// alerts (and optionally restarts mining) so lottery tickets aren't lost.

void lottup_watchdog_init(GlobalState * global_state);

// Called every few seconds by the Lottup monitor task.
void lottup_watchdog_tick(int64_t now_us);

// Sends a test alert and, if enabled, restarts mining once (not counted as a real trip).
void lottup_watchdog_test(void);

void lottup_watchdog_settings_json(cJSON * root);
// Returns false if a value was out of range (nothing is saved in that case).
bool lottup_watchdog_apply_json(cJSON * root);

// Hashing domains that stand still while the others run: below a quarter of the
// median of all domains. Marks them in `stalled` and returns how many.
#define LOTTUP_WATCHDOG_MAX_DOMAINS 64
int lottup_watchdog_stalled_domains(const float * rates, int count, bool * stalled);

#endif /* LOTTUP_WATCHDOG_H_ */
