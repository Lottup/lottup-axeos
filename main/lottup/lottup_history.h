#ifndef LOTTUP_HISTORY_H_
#define LOTTUP_HISTORY_H_

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: long-term history. Every 15 minutes the averages of hashrate,
// ASIC error, temperatures, power and fan are stored; 30 days are kept and
// survive restarts (saved on the otherwise unused www flash partition).

void lottup_history_start(GlobalState * global_state);

// Until when the miner was on before this boot, to within 15 minutes. 0 if unknown.
time_t lottup_history_on_until(void);

// Where another module can keep a file next to the history. Returns false until
// the storage has been set up; `path` stays empty if there is none.
bool lottup_history_file(const char * name, char * out, size_t len);

typedef struct {
    int records;          // 15 minute records in the period
    int mining_records;   // of which the miner was hashing
    double avg_hashrate;  // GH/s, over the mining records
    double kwh;
    double cost;          // using price_at() for each record, 0 if no price
} lottup_history_stats_t;

// Totals for records newer than `since` (unix time). Returns false if none.
bool lottup_history_stats(time_t since, float (*price_at)(time_t when), lottup_history_stats_t * out);

// Average fan % per watt over records newer than `since`, only counting records
// where the miner was hashing. Returns the number of records used.
int lottup_history_fan_per_watt(time_t since, double * fan_per_watt, double * avg_fan);

// Averages between two moments (unix time), only counting records where the
// miner was hashing. "records" says how many there were.
cJSON * lottup_history_period_json(uint32_t from, uint32_t to);

// Returns the last `hours` of history, downsampled to at most `max_points`.
cJSON * lottup_history_json(uint32_t hours, uint32_t max_points);

// How much of the last `hours` the miner spent hashing, and how long it was
// off (no records at all) or on without hashing (paused, no pool, overheated).
cJSON * lottup_history_lost_json(uint32_t hours);

#endif /* LOTTUP_HISTORY_H_ */
