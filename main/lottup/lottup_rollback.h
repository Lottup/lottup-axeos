#ifndef LOTTUP_ROLLBACK_H_
#define LOTTUP_ROLLBACK_H_

// Lottup AxeOS: if a new firmware keeps crashing right after boot, switch back
// to the other OTA partition by itself. The bootloader's own rollback can't be
// used here because OTA updates never replace the bootloader.

// Call as early as possible in app_main.
void lottup_rollback_check(void);

// Call once the firmware has run long enough to be considered healthy.
void lottup_rollback_mark_healthy(void);

#endif /* LOTTUP_ROLLBACK_H_ */
