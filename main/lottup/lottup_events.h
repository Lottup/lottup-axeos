#ifndef LOTTUP_EVENTS_H_
#define LOTTUP_EVENTS_H_

#include <stdint.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: a diary of what happened to the miner (restarts and why, power
// cuts, pool switches, pauses, overheating), so a gap in the history can be
// explained. The last 200 events are kept and survive restarts.

typedef enum {
    LOTTUP_EV_BOOT = 1,
    LOTTUP_EV_UPDATED,
    LOTTUP_EV_BACKUP_POOL,
    LOTTUP_EV_MAIN_POOL,
    LOTTUP_EV_POOLS_DOWN,
    LOTTUP_EV_POOLS_UP,
    LOTTUP_EV_PAUSED,
    LOTTUP_EV_RESUMED,
    LOTTUP_EV_OVERHEATED,
    LOTTUP_EV_COOLED,
    LOTTUP_EV_FAULT,
    LOTTUP_EV_FAULT_GONE,
    LOTTUP_EV_WIFI_DOWN,
    LOTTUP_EV_WIFI_UP,
    LOTTUP_EV_LOW_HASHRATE,     // the watchdog restarted mining
    LOTTUP_EV_NO_SHARES,        // the same
    // The numbers are stored with the events. 17 is taken by an event for changed settings.
    LOTTUP_EV_STALLED_DOMAIN = 18,   // part of a chip stopped hashing; the watchdog restarted mining
} lottup_event_t;

void lottup_events_init(GlobalState * global_state);

// Called every 5 seconds by the alerts monitor.
void lottup_events_tick(int64_t now);

// Only from the alerts monitor task (that's where the watchdog runs too).
void lottup_events_add(lottup_event_t type);

// Newest first.
cJSON * lottup_events_json(void);

#endif /* LOTTUP_EVENTS_H_ */
