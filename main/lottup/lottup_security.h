#ifndef LOTTUP_SECURITY_H_
#define LOTTUP_SECURITY_H_

#include <stdbool.h>
#include <stdint.h>

// Lottup AxeOS: optional password that locks the payout-related settings
// (pools, stratum user), firmware updates and the Lottup settings themselves.
// Unlocking opens a short window; a long press on the BOOT button also opens
// it, so a forgotten password can always be reset by someone at the device.

#define LOTTUP_UNLOCK_WINDOW_S 600

bool lottup_security_has_password(void);

// True when changes to protected settings are allowed right now.
bool lottup_security_is_unlocked(void);

// Seconds left in the current unlock window, 0 if locked or no password.
uint32_t lottup_security_unlock_seconds_left(void);

bool lottup_security_unlock(const char * password);
void lottup_security_lock(void);

// Physical presence (BOOT button long press): opens the unlock window.
void lottup_security_physical_unlock(void);

// Empty or NULL clears the password. Only call when unlocked.
void lottup_security_set_password(const char * password);

#endif /* LOTTUP_SECURITY_H_ */
