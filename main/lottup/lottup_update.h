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

#endif /* LOTTUP_UPDATE_H_ */
