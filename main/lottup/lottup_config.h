#ifndef LOTTUP_CONFIG_H_
#define LOTTUP_CONFIG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Lottup AxeOS settings live in their own NVS namespace, so they never clash
// with ESP-Miner's settings table.

// Keys shared between modules
#define LOTTUP_KEY_EL_PRICE     "el_price"   // normal / peak price per kWh
#define LOTTUP_KEY_EL_CHEAP     "el_cheap"   // cheap-hours price per kWh, 0 = single tariff
#define LOTTUP_KEY_EL_CURRENCY  "el_cur"
#define LOTTUP_KEY_CHEAP_START  "sc_start"   // minutes after midnight
#define LOTTUP_KEY_CHEAP_END    "sc_end"
#define LOTTUP_DEFAULT_CHEAP_START (22 * 60)
#define LOTTUP_DEFAULT_CHEAP_END   (8 * 60)

void lottup_config_init(void);

bool lottup_config_get_bool(const char * key, bool fallback);
void lottup_config_set_bool(const char * key, bool value);

uint16_t lottup_config_get_u16(const char * key, uint16_t fallback);
void lottup_config_set_u16(const char * key, uint16_t value);

float lottup_config_get_float(const char * key, float fallback);
void lottup_config_set_float(const char * key, float value);

// Copies into buf, returns false (and an empty or fallback string) if unset.
bool lottup_config_get_str(const char * key, char * buf, size_t len, const char * fallback);
void lottup_config_set_str(const char * key, const char * value);

#endif /* LOTTUP_CONFIG_H_ */
