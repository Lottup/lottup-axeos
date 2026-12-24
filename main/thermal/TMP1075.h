#ifndef TMP1075_H_
#define TMP1075_H_

#include <stdint.h>
#include "esp_err.h"

#define TMP1075_I2CADDR_DEFAULT 0x4A  ///< TMP1075 i2c address
#define TMP1075_TEMP_REG 0x00         ///< Temperature register
#define TMP1075_CONFIG_REG 0x01       ///< Configuration register
#define TMP1075_LOW_LIMIT 0x02        ///< Low limit register
#define TMP1075_HIGH_LIMIT 0x03       ///< High limit register
#define TMP1075_DEVICE_ID 0x0F        ///< Device ID register

#define TMP1075_VR_INDEX 2            ///< Index of the optional voltage regulator sensor

// addresses: ASIC 1, ASIC 2, voltage regulator. NULL or 0 for the defaults
// (0x4A and 0x4B, no regulator sensor).
esp_err_t TMP1075_init(int temp_offset_param, const uint8_t * addresses);

// ASIC sensors include the temperature offset. Returns -1 on failure.
float TMP1075_read_temperature(int);

#endif /* TMP1075_H_ */
