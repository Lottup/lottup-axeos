#ifndef LOTTUP_ALERTS_H_
#define LOTTUP_ALERTS_H_

#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

typedef struct GlobalState GlobalState;

// Lottup AxeOS: push alerts through ntfy and/or Telegram for the things worth
// waking up for: a found block, a big share, overheating, losing the pool,
// changed payout settings and finished autotune runs.

typedef enum {
    LOTTUP_ALERT_INFO = 0,
    LOTTUP_ALERT_HIGH,
    LOTTUP_ALERT_URGENT,
} lottup_alert_priority_t;

void lottup_alerts_start(GlobalState * global_state);

// Queue an alert. Safe to call from any task; drops the alert if the queue is full.
void lottup_alerts_send(lottup_alert_priority_t priority, const char * title, const char * body);

// Called for every share the ASIC finds (cheap; does the filtering itself).
void lottup_alerts_on_share(double diff);

// Sends a test alert. Returns false if no channel is configured.
bool lottup_alerts_test(void);

void lottup_alerts_settings_json(cJSON * root);
void lottup_alerts_apply_json(cJSON * root);

bool lottup_alerts_autotune_enabled(void);

// The real Telegram token (the settings JSON only shows it masked). For backups.
void lottup_alerts_get_telegram_token(char * buf, size_t len);
void lottup_alerts_get_telegram_chat(char * buf, size_t len);

// The language chosen for the daily summary, the message after a restart and
// the answers to Telegram commands: Portuguese, or else English. The other
// alerts are English only.
bool lottup_alerts_portuguese(void);

// Calls a method of the Telegram bot with a JSON body. False if it failed.
bool lottup_alerts_telegram_call(const char * method, const char * json);

// Sends a text to the Telegram chat only, right away (takes a few seconds).
// False if Telegram isn't set up or didn't take it.
bool lottup_alerts_telegram_text(const char * text);

#endif /* LOTTUP_ALERTS_H_ */
