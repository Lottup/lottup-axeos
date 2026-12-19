#ifndef LOTTUP_UPDATE_H_
#define LOTTUP_UPDATE_H_

#include <stdbool.h>
#include "cJSON.h"

// Lottup AxeOS: check GitHub for a newer Lottup AxeOS release and install it
// over HTTPS. The download is checked against the release's .sha256 file
// before the miner is allowed to boot it.

#define LOTTUP_UPDATE_REPO "Lottup/lottup-axeos"

// Asks GitHub for the latest release. Caller owns the returned object:
// {current, latest, newer, devBuild, publishedAt, notesUrl, error?}
cJSON * lottup_update_check(void);

// Starts installing the release found by the last check (newer or not, so a
// development build can go back to a release). Returns false if the last check
// found nothing installable or an update is already running.
bool lottup_update_install(void);

// {state: idle|downloading|verifying|done|error, progress (0-100), message}
cJSON * lottup_update_status(void);

// Automatic updates: once a day, look for a newer Lottup AxeOS release (only
// Lottup releases, never the official ESP-Miner ones), send one alert per new
// version and, if enabled, install it in the chosen night window. Runs in the
// caller's task, which needs an internal-RAM stack of at least 8 KB.
void lottup_update_daily(void);

void lottup_update_settings_json(cJSON * root);
bool lottup_update_apply_json(cJSON * root);

#endif /* LOTTUP_UPDATE_H_ */
