#ifndef LOTTUP_POOLS_H_
#define LOTTUP_POOLS_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: pool advisor. Measures how quickly the public solo pools, a
// mining server at home and the pools you have set up answer this miner.
// Nothing is mined; the connection is closed right after the first reply.

void lottup_pools_init(GlobalState * global_state);

// What can be tested: {pools: [{host, port, fee, solo, configured, own}]}
cJSON * lottup_pools_list(void);

// Tests one server from that list (takes up to a few seconds): the same fields
// plus connectMs, ms (time to answer) or error. NULL if it failed, with
// *known false if the server isn't on the list. Caller owns the result.
cJSON * lottup_pools_test(const char * host, uint16_t port, bool * known);

void lottup_pools_settings_json(cJSON * root);
bool lottup_pools_apply_json(cJSON * root);

#endif /* LOTTUP_POOLS_H_ */
