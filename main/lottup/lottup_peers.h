#ifndef LOTTUP_PEERS_H_
#define LOTTUP_PEERS_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: the miners watch each other. A miner that is off, crashed or cut
// off from the network can't say so itself, so one of the others does.

#define LOTTUP_PEERS_MAX 8

void lottup_peers_init(GlobalState * global_state);
void lottup_peers_tick(int64_t now_us);

// Who speaks up when a miner stops answering: the miner with the lowest address
// among those still reachable, so the alert comes once. Addresses as numbers.
bool lottup_peers_is_notifier(uint32_t own, const uint32_t * reachable, int count);

// "192.168.1.42" as a number that sorts like the address; 0 if it isn't one.
uint32_t lottup_peers_address(const char * text);

// What this miner answers when another one asks whether it is alive.
cJSON * lottup_peers_ping_json(void);

void lottup_peers_settings_json(cJSON * root);
bool lottup_peers_apply_json(cJSON * root);

#endif /* LOTTUP_PEERS_H_ */
