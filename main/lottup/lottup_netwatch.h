#ifndef LOTTUP_NETWATCH_H_
#define LOTTUP_NETWATCH_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: keeps an eye on the Bitcoin network through mempool.space.
//  * an alert when a solo miner (Solo CK, Public Pool, ...) finds a block
//  * the next difficulty change, with an alert a day before and after it,
//    and how it moves your odds
//  * a countdown to the next halving, with alerts 100, 30, 7 and 1 day before
// It also runs the daily Lottup update check (see lottup_update.h), so only
// one short-lived TLS task exists at a time.

void lottup_netwatch_init(GlobalState * global_state);

// Called every few seconds by the Lottup monitor task.
void lottup_netwatch_tick(int64_t now_us);

// Last known block height, 0 = not known.
uint32_t lottup_netwatch_height(void);

// What one bitcoin costs right now in "USD", "EUR", ..., asked from
// mempool.space (takes a few seconds). False if following the network is
// switched off or there was no answer.
bool lottup_netwatch_price(const char * currency, double * price);

// Caller owns the returned object.
cJSON * lottup_netwatch_json(void);

void lottup_netwatch_settings_json(cJSON * root);
bool lottup_netwatch_apply_json(cJSON * root);

#endif /* LOTTUP_NETWATCH_H_ */
