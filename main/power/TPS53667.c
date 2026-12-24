#include <math.h>
#include <stdio.h>

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "asic_reset.h"
#include "i2c_bitaxe.h"
#include "TPS53667.h"

#define GPIO_VR_ENABLE CONFIG_GPIO_ASIC_ENABLE
#define GPIO_LDO_ENABLE GPIO_NUM_13

// PMBus commands
#define PMBUS_ON_OFF_CONFIG       0x02
#define PMBUS_CLEAR_FAULTS        0x03
#define PMBUS_RESTORE_DEFAULT_ALL 0x12
#define PMBUS_VOUT_COMMAND        0x21
#define PMBUS_VOUT_MAX            0x24
#define PMBUS_IOUT_OC_FAULT_LIMIT 0x46
#define PMBUS_IOUT_OC_WARN_LIMIT  0x4A
#define PMBUS_OT_FAULT_LIMIT      0x4F
#define PMBUS_OT_WARN_LIMIT       0x51
#define PMBUS_IIN_OC_FAULT_LIMIT  0x5B
#define PMBUS_IIN_OC_WARN_LIMIT   0x5D
#define PMBUS_STATUS_VOUT         0x7A
#define PMBUS_STATUS_IOUT         0x7B
#define PMBUS_STATUS_INPUT        0x7C
#define PMBUS_STATUS_TEMPERATURE  0x7D
#define PMBUS_READ_VIN            0x88
#define PMBUS_READ_IOUT           0x8C
#define PMBUS_READ_PIN            0x97
#define PMBUS_MFR_SPECIFIC_00     0xD0 // per-phase overcurrent limit
#define PMBUS_MFR_SPECIFIC_04     0xD4 // measured output voltage, 2^-9 V per bit
#define PMBUS_MFR_SPECIFIC_10     0xDA // maximum current (sense scaling)
#define PMBUS_MFR_SPECIFIC_12     0xDC // switching frequency
#define PMBUS_MFR_SPECIFIC_13     0xDD // operating mode, phase shedding
#define PMBUS_MFR_SPECIFIC_16     0xE0 // input undervoltage lockout
#define PMBUS_MFR_SPECIFIC_19     0xE3
#define PMBUS_MFR_SPECIFIC_20     0xE4 // number of phases - 1
#define PMBUS_MFR_SPECIFIC_24     0xE8 // phase disable mask
#define PMBUS_MFR_SPECIFIC_44     0xFC // device code

// NerdOctaxe Gamma Rev 3.x: 6 phases, 24.9 kOhm current sense = 240 A full scale
#define NUM_PHASES      6
#define IMAX_A          240
#define IOUT_FAULT_A    235.0f
#define IIN_WARN_A      25.0f
#define IIN_FAULT_A     28.0f
#define OT_WARN_C       95.0f
#define OT_FAULT_C      125.0f
#define LIMIT           0x80

#define VID_BASE_MV     250
#define VID_STEP_MV     5
// 1.000 V. The controller comes back with this after a reset, so it's never
// set on purpose: reading it back means the regulator lost its settings.
#define VID_FACTORY     0x97

#define VOUT_DEAD_MV    500

static const char * TAG = "TPS53667";

static i2c_master_dev_handle_t dev_handle;
static bool initialized;
static volatile bool locked_off;
static bool ldo_on;
static volatile uint8_t active_vid; // 0 = output off
static char error_message[64];

static esp_err_t read_byte(uint8_t command, uint8_t * value)
{
    return i2c_bitaxe_register_read(dev_handle, command, value, 1);
}

static esp_err_t read_word(uint8_t command, uint16_t * value)
{
    uint8_t data[2];
    esp_err_t err = i2c_bitaxe_register_read(dev_handle, command, data, 2);
    if (err == ESP_OK) *value = (uint16_t) ((data[1] << 8) | data[0]);
    return err;
}

static esp_err_t write_byte(uint8_t command, uint8_t value)
{
    return i2c_bitaxe_register_write_byte(dev_handle, command, value);
}

static esp_err_t write_word(uint8_t command, uint16_t value)
{
    return i2c_bitaxe_register_write_word(dev_handle, command, value);
}

uint8_t TPS53667_mv_to_vid(uint16_t mv)
{
    if (mv < TPS53667_VOUT_MIN_MV || mv > TPS53667_VOUT_MAX_MV) return 0;
    uint8_t vid = (uint8_t) ((mv - VID_BASE_MV) / VID_STEP_MV + 1);
    return vid == VID_FACTORY ? VID_FACTORY - 1 : vid;
}

float TPS53667_slinear11_to_float(uint16_t value)
{
    int exponent = value >> 11;
    int mantissa = value & 0x7FF;
    if (exponent & 0x10) exponent -= 0x20;
    if (mantissa & 0x400) mantissa -= 0x800;
    return ldexpf((float) mantissa, exponent);
}

uint16_t TPS53667_float_to_slinear11(float value)
{
    if (value <= 0.0f) return 0;
    for (int e = -16; e <= 15; e++) {
        long m = lroundf(ldexpf(value, -e));
        if (m <= 1023) return (uint16_t) (((e & 0x1F) << 11) | m);
    }
    return 0;
}

static float read_slinear11(uint8_t command)
{
    uint16_t value;
    if (!initialized || read_word(command, &value) != ESP_OK) return 0.0f;
    return TPS53667_slinear11_to_float(value);
}

static esp_err_t configure_enable_pins(void)
{
    // Levels first, so the pins never go high while becoming outputs
    gpio_set_level(GPIO_VR_ENABLE, 0);
    gpio_set_level(GPIO_LDO_ENABLE, 0);
    gpio_config_t conf = {
        .pin_bit_mask = (1ULL << GPIO_VR_ENABLE) | (1ULL << GPIO_LDO_ENABLE),
        .mode = GPIO_MODE_OUTPUT,
    };
    return gpio_config(&conf);
}

void TPS53667_lock_off(void)
{
    locked_off = true;
    gpio_set_level(GPIO_VR_ENABLE, 0);
    asic_hold_reset_low();
    active_vid = 0;
}

bool TPS53667_is_on(void)
{
    return active_vid != 0;
}

void TPS53667_power_off(void)
{
    gpio_set_level(GPIO_VR_ENABLE, 0);
    asic_hold_reset_low();
    active_vid = 0;
    if (ldo_on) {
        // The core has to discharge before the I/O supplies go away
        vTaskDelay(pdMS_TO_TICKS(500));
        gpio_set_level(GPIO_LDO_ENABLE, 0);
        ldo_on = false;
    }
}

static void ldo_enable(void)
{
    if (ldo_on) return;
    gpio_set_level(GPIO_LDO_ENABLE, 1);
    ldo_on = true;
    vTaskDelay(pdMS_TO_TICKS(100));
}

static esp_err_t configure(void)
{
    uint16_t device_code = 0;
    ESP_RETURN_ON_ERROR(read_word(PMBUS_MFR_SPECIFIC_44, &device_code), TAG, "No answer. Is the 12 V supply connected?");
    if (device_code != TPS53667_DEVICE_CODE) {
        ESP_LOGE(TAG, "Wrong regulator: device code 0x%04X, expected 0x%04X. Only NerdOctaxe Gamma Rev 3.x is supported.",
                 device_code, TPS53667_DEVICE_CODE);
        return ESP_ERR_NOT_SUPPORTED;
    }

    ESP_RETURN_ON_ERROR(i2c_bitaxe_register_write_addr(dev_handle, PMBUS_CLEAR_FAULTS), TAG, "CLEAR_FAULTS");
    ESP_RETURN_ON_ERROR(i2c_bitaxe_register_write_addr(dev_handle, PMBUS_RESTORE_DEFAULT_ALL), TAG, "RESTORE_DEFAULT_ALL");

    // The regulator has to confirm the settings that protect the board. It may
    // round the others (check 0: log only).
    const struct {
        uint8_t command;
        bool word;
        uint16_t value;
        uint8_t check; // bits that must match, or LIMIT: a value to compare within 5%
    } settings[] = {
        {PMBUS_ON_OFF_CONFIG,       false, 0x17, 0x1F},       // output follows the enable pin
        {PMBUS_MFR_SPECIFIC_12,     false, 0x20, 0},       // 500 kHz
        {PMBUS_MFR_SPECIFIC_10,     false, IMAX_A, 0xFF},
        {PMBUS_MFR_SPECIFIC_13,     false, 0x89, 0},       // no phase shedding
        {PMBUS_MFR_SPECIFIC_20,     false, NUM_PHASES - 1, 0x07},
        {PMBUS_MFR_SPECIFIC_24,     false, 0x00, 0x3F},       // no phase disabled
        {PMBUS_VOUT_MAX,            true,  TPS53667_mv_to_vid(TPS53667_VOUT_MAX_MV), 0xFF},
        {PMBUS_MFR_SPECIFIC_00,     false, 0x07, 0},       // 45 A per phase
        {PMBUS_MFR_SPECIFIC_16,     false, 0x01, 0},
        {PMBUS_MFR_SPECIFIC_19,     true,  0x0003, 0},
        {PMBUS_OT_WARN_LIMIT,       true,  TPS53667_float_to_slinear11(OT_WARN_C), 0},
        {PMBUS_OT_FAULT_LIMIT,      true,  TPS53667_float_to_slinear11(OT_FAULT_C), LIMIT},
        {PMBUS_IOUT_OC_WARN_LIMIT,  true,  TPS53667_float_to_slinear11(IOUT_FAULT_A), 0},
        {PMBUS_IOUT_OC_FAULT_LIMIT, true,  TPS53667_float_to_slinear11(IOUT_FAULT_A), LIMIT},
        {PMBUS_IIN_OC_WARN_LIMIT,   true,  TPS53667_float_to_slinear11(IIN_WARN_A), 0},
        {PMBUS_IIN_OC_FAULT_LIMIT,  true,  TPS53667_float_to_slinear11(IIN_FAULT_A), LIMIT},
    };

    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
        esp_err_t err = settings[i].word ? write_word(settings[i].command, settings[i].value)
                                         : write_byte(settings[i].command, (uint8_t) settings[i].value);
        ESP_RETURN_ON_ERROR(err, TAG, "Failed to write register 0x%02X", settings[i].command);

        uint8_t byte = 0;
        uint16_t readback = 0;
        err = settings[i].word ? read_word(settings[i].command, &readback) : read_byte(settings[i].command, &byte);
        if (!settings[i].word) readback = byte;
        if (err != ESP_OK || readback != settings[i].value) {
            ESP_LOGW(TAG, "Register 0x%02X: wrote 0x%04X, read 0x%04X (%s)",
                     settings[i].command, settings[i].value, readback, esp_err_to_name(err));
        }

        bool confirmed = true;
        if (settings[i].check == LIMIT) {
            float limit = TPS53667_slinear11_to_float(settings[i].value);
            confirmed = fabsf(TPS53667_slinear11_to_float(readback) - limit) <= limit * 0.05f;
        } else if (settings[i].check) {
            confirmed = ((readback ^ settings[i].value) & settings[i].check) == 0;
        }
        if (settings[i].check && (err != ESP_OK || !confirmed)) {
            ESP_LOGE(TAG, "The regulator didn't accept register 0x%02X. Its output stays off.", settings[i].command);
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

// Runs on every esp_restart(), so updates and restarts never leave the core powered
static void shutdown_handler(void)
{
    locked_off = true; // no other task can turn it on again
    TPS53667_power_off();
}

esp_err_t TPS53667_init(void)
{
    initialized = false;
    active_vid = 0;
    ldo_on = false;

    ESP_RETURN_ON_ERROR(asic_hold_reset_low(), TAG, "Failed to hold the ASICs in reset");
    ESP_RETURN_ON_ERROR(configure_enable_pins(), TAG, "Failed to configure the enable pins");
    vTaskDelay(pdMS_TO_TICKS(250));

    if (!dev_handle) {
        ESP_RETURN_ON_ERROR(i2c_bitaxe_add_device(TPS53667_I2CADDR, &dev_handle, TAG), TAG, "Failed to add device");
    }

    ldo_enable();
    esp_err_t err = configure();
    if (err != ESP_OK) {
        TPS53667_power_off();
        return err;
    }

    esp_register_shutdown_handler(shutdown_handler); // no effect if already registered
    initialized = true;
    ESP_LOGI(TAG, "Configured, output off. Vin %.2f V", TPS53667_get_vin());
    return ESP_OK;
}

esp_err_t TPS53667_set_vout(float volts)
{
    if (volts == 0.0f) {
        TPS53667_power_off();
        return ESP_OK;
    }
    if (!initialized || locked_off) return ESP_ERR_INVALID_STATE;

    uint8_t vid = volts > 0.0f && volts < 2.0f ? TPS53667_mv_to_vid((uint16_t) lroundf(volts * 1000.0f)) : 0;
    if (vid == 0) {
        ESP_LOGE(TAG, "%.3f V is outside %d-%d mV", volts, TPS53667_VOUT_MIN_MV, TPS53667_VOUT_MAX_MV);
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = ESP_OK;
    if (active_vid == 0) {
        ldo_enable();
        err = i2c_bitaxe_register_write_addr(dev_handle, PMBUS_CLEAR_FAULTS);
        if (err == ESP_OK) err = write_word(PMBUS_VOUT_COMMAND, vid);
        if (err == ESP_OK && locked_off) err = ESP_ERR_INVALID_STATE; // a fault came in meanwhile
        if (err == ESP_OK) {
            gpio_set_level(GPIO_VR_ENABLE, 1);
            if (locked_off) gpio_set_level(GPIO_VR_ENABLE, 0); // or right now
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }

    uint16_t readback = 0;
    if (err == ESP_OK) err = write_word(PMBUS_VOUT_COMMAND, vid);
    if (err == ESP_OK) err = read_word(PMBUS_VOUT_COMMAND, &readback);
    if (err == ESP_OK && (readback & 0xFF) != vid) err = ESP_ERR_INVALID_RESPONSE;
    if (locked_off) err = ESP_ERR_INVALID_STATE; // a fault came in meanwhile
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Setting %.3f V failed (VID 0x%02X, read 0x%04X): %s. Output off.", volts, vid, readback, esp_err_to_name(err));
        TPS53667_power_off();
        return err;
    }

    active_vid = vid;
    if (locked_off) TPS53667_power_off();
    return ESP_OK;
}

esp_err_t TPS53667_check_status(void)
{
    if (active_vid == 0) return ESP_OK;

    uint8_t vout, iout, input, temp;
    uint16_t vid, vout_raw;
    esp_err_t err;
    if ((err = read_byte(PMBUS_STATUS_VOUT, &vout)) != ESP_OK
        || (err = read_byte(PMBUS_STATUS_IOUT, &iout)) != ESP_OK
        || (err = read_byte(PMBUS_STATUS_INPUT, &input)) != ESP_OK
        || (err = read_byte(PMBUS_STATUS_TEMPERATURE, &temp)) != ESP_OK
        || (err = read_word(PMBUS_VOUT_COMMAND, &vid)) != ESP_OK
        || (err = read_word(PMBUS_MFR_SPECIFIC_04, &vout_raw)) != ESP_OK) {
        return err == ESP_ERR_INVALID_STATE ? ESP_FAIL : err;
    }

    unsigned vout_mv = vout_raw * 1000u / 512u;
    const char * what = NULL;
    if (iout & 0x80) what = "output overcurrent";
    else if (vout & 0x80) what = "output overvoltage";
    else if (vout & 0x10) what = "output undervoltage";
    else if (temp & 0x80) what = "overtemperature";
    else if (input & 0x80) what = "input overvoltage";
    else if (input & 0x10) what = "input undervoltage";
    else if (input & 0x04) what = "input overcurrent";
    else if ((vid & 0xFF) != active_vid) what = "lost its settings";
    else if (vout_mv < VOUT_DEAD_MV) what = "no output";
    if (!what) return ESP_OK;

    snprintf(error_message, sizeof(error_message), "Regulator: %s", what);
    ESP_LOGE(TAG, "%s (VOUT %02X IOUT %02X INPUT %02X TEMP %02X VID %04X, %u mV)", error_message, vout, iout, input, temp, vid, vout_mv);
    return ESP_ERR_INVALID_STATE;
}

const char * TPS53667_get_error_message(void)
{
    return error_message;
}

float TPS53667_get_vin(void)
{
    return read_slinear11(PMBUS_READ_VIN);
}

float TPS53667_get_pin(void)
{
    return read_slinear11(PMBUS_READ_PIN);
}

esp_err_t TPS53667_read_pin(float * watts)
{
    uint16_t value;
    if (!initialized) return ESP_ERR_INVALID_STATE;
    esp_err_t err = read_word(PMBUS_READ_PIN, &value);
    if (err == ESP_OK) *watts = TPS53667_slinear11_to_float(value);
    return err;
}

float TPS53667_get_iout(void)
{
    return read_slinear11(PMBUS_READ_IOUT);
}

float TPS53667_get_vout(void)
{
    uint16_t value;
    if (!initialized || read_word(PMBUS_MFR_SPECIFIC_04, &value) != ESP_OK) return 0.0f;
    return value / 512.0f;
}
