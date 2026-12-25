#ifndef LOTTUP_SCREEN_H_
#define LOTTUP_SCREEN_H_

#include <stdbool.h>
#include <stdint.h>
#include "cJSON.h"

// Lottup AxeOS: turns the miner's small screen off at night (it wears an OLED
// to keep it lit). A press on the BOOT button still wakes it for a moment.

// Loads the schedule into RAM. Call once at boot from a task with an
// internal-RAM stack.
void lottup_screen_init(void);

// True while the screen should be dark. Reads only RAM, so it's safe from the
// display task.
bool lottup_screen_night(void);

// True if "Screen at night" is turned on, whatever the time.
bool lottup_screen_night_enabled(void);

// Lights the screen for `seconds`, whatever the timeout or night schedule.
void lottup_screen_wake(int seconds);

// Turns the screen off until it's woken again (web interface or BOOT button).
void lottup_screen_sleep(void);

// True while put to sleep. `inactive_ms` is LVGL's time since the last
// activity; newer activity ends the sleep. RAM only, for the display task.
bool lottup_screen_asleep(uint32_t inactive_ms);

// True once after a wake: the screen shows the Lottup logo, then the
// information. RAM only, for the display task.
bool lottup_screen_take_logo_request(void);

// True while a wake from the web interface is running. RAM only.
bool lottup_screen_awake(void);

void lottup_screen_settings_json(cJSON * root);
bool lottup_screen_apply_json(cJSON * root);

#endif /* LOTTUP_SCREEN_H_ */
