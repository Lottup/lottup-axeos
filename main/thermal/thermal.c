#include "thermal.h"
#include "device_config.h"
#include "global_state.h"

#include "esp_log.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "EMC2101.h"
#include "EMC2103.h"
#include "EMC2302.h"
#include "TMP1075.h"

static const char * TAG = "thermal";

#define BM1373_TEMP_SCALE 0.9613546f
#define BM1373_TEMP_OFFSET (-5.0858026f)
#define NAJA_DUO_DIODE2_TEMP_OFFSET (-10.7f)
#define NERDOCTAXE_VR_TEMP_OFFSET 8.0f // from ESP-Miner-NerdQAxePlus

// Up to 200 W: don't turn the ASICs on unless every temperature sensor answers
// and both fans turn. Core power is still off at this point.
static esp_err_t check_cooling(void)
{
    float temp1 = TMP1075_read_temperature(0);
    float temp2 = TMP1075_read_temperature(1);
    float vr_temp = Thermal_get_vr_temp();
    ESP_LOGI(TAG, "ASIC %.1f C / %.1f C, regulator %.1f C", temp1, temp2, vr_temp);
    ESP_RETURN_ON_FALSE(temp1 > 0 && temp2 > 0 && vr_temp > 0, ESP_ERR_INVALID_RESPONSE, TAG, "A temperature sensor doesn't answer");

    uint16_t rpm1 = 0, rpm2 = 0;
    for (int i = 0; i < 50; i++) {
        rpm1 = EMC2302_get_fan_speed();
        rpm2 = EMC2302_get_fan2_speed();
        if (rpm1 > 0 && rpm2 > 0) {
            ESP_LOGI(TAG, "Fans: %u / %u RPM", rpm1, rpm2);
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGE(TAG, "Not every fan is turning: fan 1 %u RPM, fan 2 %u RPM", rpm1, rpm2);
    return ESP_ERR_NOT_FOUND;
}

esp_err_t Thermal_init(DeviceConfig * DEVICE_CONFIG)
{
    if (DEVICE_CONFIG->EMC2101) {
        ESP_RETURN_ON_ERROR(EMC2101_init(DEVICE_CONFIG->temp_offset), TAG, "Failed to initialise EMC2101");
        // TODO: Improve this check.
        if (DEVICE_CONFIG->emc_ideality_factor != 0x00) {
            ESP_LOGI(TAG, "EMC2101 configuration: Ideality Factor: %02x, Beta Compensation: %02x", DEVICE_CONFIG->emc_ideality_factor, DEVICE_CONFIG->emc_beta_compensation);
            EMC2101_set_ideality_factor(DEVICE_CONFIG->emc_ideality_factor);
            EMC2101_set_beta_compensation(DEVICE_CONFIG->emc_beta_compensation);
        }
    }
    if (DEVICE_CONFIG->EMC2103) {
        ESP_RETURN_ON_ERROR(EMC2103_init(DEVICE_CONFIG->temp_offset,
                                         DEVICE_CONFIG->temp_flip,
                                         DEVICE_CONFIG->emc_direct_pwm),
                            TAG,
                            "Failed to initialise EMC2103");
        if (DEVICE_CONFIG->emc_ideality_factor != 0x00) {
            ESP_RETURN_ON_ERROR(EMC2103_set_ideality_factor(DEVICE_CONFIG->emc_ideality_factor),
                                TAG, "Failed to set EMC2103 ideality factor");
            ESP_RETURN_ON_ERROR(EMC2103_set_beta_compensation(DEVICE_CONFIG->emc_beta_compensation),
                                TAG, "Failed to set EMC2103 beta compensation");
        }
        if (DEVICE_CONFIG->family.asic.id == BM1373) {
            ESP_RETURN_ON_ERROR(EMC2103_set_external_temp_calibration(
                                    1, BM1373_TEMP_SCALE, BM1373_TEMP_OFFSET),
                                TAG, "Failed to calibrate BM1373 diode 1");
            ESP_RETURN_ON_ERROR(EMC2103_set_external_temp_calibration(
                                    2, BM1373_TEMP_SCALE,
                                    BM1373_TEMP_OFFSET + NAJA_DUO_DIODE2_TEMP_OFFSET),
                                TAG, "Failed to calibrate BM1373 diode 2");
        }
    }
    if (DEVICE_CONFIG->EMC2302) {
        ESP_RETURN_ON_ERROR(EMC2302_init(DEVICE_CONFIG->emc2302_addr), TAG, "Failed to initialise EMC2302");
    }
    if (DEVICE_CONFIG->TMP1075) {
        ESP_RETURN_ON_ERROR(TMP1075_init(DEVICE_CONFIG->temp_offset, DEVICE_CONFIG->tmp1075_addr), TAG, "Failed to initialise TMP1075");
    }
    if (DEVICE_CONFIG->TPS53667) {
        ESP_RETURN_ON_ERROR(check_cooling(), TAG, "Cooling check failed, the ASICs stay off");
    }

    return ESP_OK;
}

//percent is a float between 0.0 and 1.0
esp_err_t Thermal_set_fan_percent(DeviceConfig * DEVICE_CONFIG, float percent)
{
    if (DEVICE_CONFIG->EMC2101) {
        return EMC2101_set_fan_speed(percent);
    }
    if (DEVICE_CONFIG->EMC2103) {
        return EMC2103_set_fan_speed(percent);
    }
    if (DEVICE_CONFIG->EMC2302) {
        return EMC2302_set_fan_speed(percent);
    }
    return ESP_OK;
}

uint16_t Thermal_get_fan_speed(DeviceConfig * DEVICE_CONFIG) 
{
    if (DEVICE_CONFIG->EMC2101) {
        return EMC2101_get_fan_speed();
    }
    if (DEVICE_CONFIG->EMC2103) {
        return EMC2103_get_fan_speed();
    }
    if (DEVICE_CONFIG->EMC2302) {
        return EMC2302_get_fan_speed();
    }
    return 0;
}

uint16_t Thermal_get_fan2_speed(DeviceConfig * DEVICE_CONFIG) 
{
    if (DEVICE_CONFIG->EMC2302) {
        return EMC2302_get_fan2_speed();
    }
    return 0;
}

float Thermal_get_chip_temp(GlobalState * GLOBAL_STATE)
{
    // The NerdOctaxe sensors sit on the board and also work with the ASICs off
    if (!GLOBAL_STATE->ASIC_initalized && !GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        return -1;
    }

    if (GLOBAL_STATE->DEVICE_CONFIG.EMC2101) {
        if (GLOBAL_STATE->DEVICE_CONFIG.emc_internal_temp) {
            return EMC2101_get_internal_temp();
        } else {
            return EMC2101_get_external_temp();
        }
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.EMC2103) {
        return EMC2103_get_external_temp();
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.TMP1075) {
        return TMP1075_read_temperature(0);
    }
    return -1;
}

float Thermal_get_chip_temp2(GlobalState * GLOBAL_STATE)
{
    // The NerdOctaxe sensors sit on the board and also work with the ASICs off
    if (!GLOBAL_STATE->ASIC_initalized && !GLOBAL_STATE->DEVICE_CONFIG.TPS53667) {
        return -1;
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.EMC2103) {
        return EMC2103_get_external_temp2();
    }
    if (GLOBAL_STATE->DEVICE_CONFIG.TMP1075) {
        return TMP1075_read_temperature(1);
    }
    return -1;
}

float Thermal_get_vr_temp(void)
{
    float temp = TMP1075_read_temperature(TMP1075_VR_INDEX);
    return temp == -1 ? -1 : temp + NERDOCTAXE_VR_TEMP_OFFSET;
}
