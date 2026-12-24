#ifndef TPS53667_H_
#define TPS53667_H_

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// TI TPS53667 6-phase buck controller, as used on the NerdOctaxe Gamma Rev 3.x.
// Register values are ported from ESP-Miner-NerdQAxePlus (GPLv3),
// main/boards/drivers/TPS53667.cpp and TPS53647.cpp.

#define TPS53667_I2CADDR 0x71
#define TPS53667_DEVICE_CODE 0x01F8

#define TPS53667_VOUT_MIN_MV 800
#define TPS53667_VOUT_MAX_MV 1300

// Holds the core supply and the ASIC I/O supplies off. Uses GPIOs only, so it
// also works when the I2C bus doesn't.
void TPS53667_power_off(void);

// Brings up the ASIC I/O supplies and configures the regulator. The core
// supply stays off until TPS53667_set_vout() is called.
esp_err_t TPS53667_init(void);

// Cuts the core supply at once and keeps it off until the next restart. Uses
// GPIOs only and doesn't wait, so any task can call it.
void TPS53667_lock_off(void);
bool TPS53667_is_on(void);

// 0 turns the output off. Anything out of range or not confirmed by the
// regulator is an error; a failed write also turns the output off.
esp_err_t TPS53667_set_vout(float volts);

// ESP_OK: healthy (or off). ESP_ERR_INVALID_STATE: the regulator reports a
// fault, see TPS53667_get_error_message(). Other errors: it can't be read.
esp_err_t TPS53667_check_status(void);
const char * TPS53667_get_error_message(void);

// Telemetry. Returns 0 if it can't be read.
float TPS53667_get_vin(void);   // V
float TPS53667_get_pin(void);   // W, regulator input
esp_err_t TPS53667_read_pin(float * watts); // same, but tells a failed reading from 0 W
float TPS53667_get_iout(void);  // A
float TPS53667_get_vout(void);  // V

// Conversions
uint8_t TPS53667_mv_to_vid(uint16_t mv);
float TPS53667_slinear11_to_float(uint16_t value);
uint16_t TPS53667_float_to_slinear11(float value);

#endif /* TPS53667_H_ */
