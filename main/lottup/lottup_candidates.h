#ifndef LOTTUP_CANDIDATES_H_
#define LOTTUP_CANDIDATES_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"
#include "mining.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: a permanent record of every share that met the network
// difficulty: the block header, where it was sent and what the pool answered.
// If the one share that matters is ever found, this says what happened to it.
//
// A candidate is not a block yet: the pool has to accept it, the network has to
// accept the pool's block, and it has to stay in the chain.

#define LOTTUP_CANDIDATES_KEPT 4

void lottup_candidates_init(GlobalState * global_state);

// From the task that reads the chips, after the share was handed to the pool
// connection. Cheap for an ordinary share; never writes to flash itself.
// `uid` is the id the share was sent with (Stratum V1), or -1.
void lottup_candidates_check(const bm_job * job, uint32_t nonce, uint32_t rolled_version, double diff, int uid, bool sent);

// From the pool connection, for every answer to a share. `uid` -1: the
// protocol doesn't say which share (Stratum V2), so the first answer counts.
void lottup_candidates_answer(int uid, bool accepted, const char * reason);

// Every 5 seconds: saves a new record and tells the owner what the pool said.
void lottup_candidates_tick(int64_t now_us);

// The 80 bytes that were hashed, as the network sees them.
void lottup_candidates_header(const bm_job * job, uint32_t nonce, uint32_t rolled_version, uint8_t header[80]);

// Newest first.
cJSON * lottup_candidates_json(void);

#endif /* LOTTUP_CANDIDATES_H_ */
