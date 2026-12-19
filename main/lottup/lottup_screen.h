#ifndef LOTTUP_SCREEN_H_
#define LOTTUP_SCREEN_H_

#include <stdbool.h>
#include "cJSON.h"

// Lottup AxeOS: turns the miner's small screen off at night (it wears an OLED
// to keep it lit). A press on the BOOT button still wakes it for a moment.

// Loads the schedule into RAM. Call once at boot from a task with an
// internal-RAM stack.
void lottup_screen_init(void);

// True while the screen should be dark. Reads only RAM, so it's safe from the
// display task.
bool lottup_screen_night(void);

// Lights the screen for `seconds`, whatever the timeout or night schedule.
void lottup_screen_wake(int seconds);

// True while a wake from the web interface is running. RAM only.
bool lottup_screen_awake(void);

void lottup_screen_settings_json(cJSON * root);
bool lottup_screen_apply_json(cJSON * root);

#endif /* LOTTUP_SCREEN_H_ */
