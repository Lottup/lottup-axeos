#include <stdio.h>
#include "esp_log.h"
#include "i2c_bitaxe.h"

#include "TMP1075.h"

static const char *TAG = "TMP1075";

static i2c_master_dev_handle_t tmp1075_dev_handle[3];

static int temp_offset;

/**
 * @brief Initialize the TMP1075 sensor.
 *
 * @return esp_err_t ESP_OK on success, or an error code on failure.
 */
esp_err_t TMP1075_init(int temp_offset_param, const uint8_t * addresses)
{
    bool custom = addresses && addresses[0];
    ESP_ERROR_CHECK(i2c_bitaxe_add_device(custom ? addresses[0] : TMP1075_I2CADDR_DEFAULT    , &tmp1075_dev_handle[0], TAG));
    ESP_ERROR_CHECK(i2c_bitaxe_add_device(custom ? addresses[1] : TMP1075_I2CADDR_DEFAULT + 1, &tmp1075_dev_handle[1], TAG));
    if (custom && addresses[TMP1075_VR_INDEX]) {
        ESP_ERROR_CHECK(i2c_bitaxe_add_device(addresses[TMP1075_VR_INDEX], &tmp1075_dev_handle[TMP1075_VR_INDEX], TAG));
    }

    temp_offset = temp_offset_param;

    return ESP_OK;
}

float TMP1075_read_temperature(int device_index)
{
    if (device_index < 0 || device_index > TMP1075_VR_INDEX || !tmp1075_dev_handle[device_index]) {
        ESP_LOGE(TAG, "Invalid device index");
        return -1;
    }
    
    uint8_t data[2];
    esp_err_t err = i2c_bitaxe_register_read(tmp1075_dev_handle[device_index], TMP1075_TEMP_REG, data, 2);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to read temperature from device index %d: %s", device_index, esp_err_to_name(err));
        return -1;
    }

    int16_t raw_temp = ((int16_t)data[0] << 8) | data[1];
    raw_temp = raw_temp >> 4;
    float result = raw_temp * 0.0625f;
    return device_index == TMP1075_VR_INDEX ? result : result + temp_offset;
}
