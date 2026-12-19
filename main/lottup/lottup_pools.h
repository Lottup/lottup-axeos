#ifndef LOTTUP_POOLS_H_
#define LOTTUP_POOLS_H_

#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: pool advisor. Measures how long it takes to open a connection
// to well-known solo pools and to the pools you have set up, so you can pick
// the closest one. Nothing is mined or sent; the connection is closed at once.

void lottup_pools_init(GlobalState * global_state);

// Runs the measurements (takes a few seconds). Caller owns the result:
// {pools: [{host, port, fee, solo, configured, ms | error}]}
cJSON * lottup_pools_test(void);

#endif /* LOTTUP_POOLS_H_ */
