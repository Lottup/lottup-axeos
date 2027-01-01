#include <string.h>
#include "device_config.h"
#include "nvs_config.h"
#include "global_state.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))

static const char * TAG = "device_config";

#define NERDOCTAXE_VERSION "nerdoctaxe-3.1"
#define NERDOCTAXE_REGULATOR_PIN GPIO_NUM_3 // high on Rev 3.x (TPS53667)

// The stock NerdOctaxe firmware doesn't save a board version, so after updating
// from it the board has to be recognised by its hardware. Only reads: the
// regulator itself is checked before the ASICs get power.
static bool is_nerdoctaxe(void)
{
    gpio_config_t conf = {
        .pin_bit_mask = 1ULL << NERDOCTAXE_REGULATOR_PIN,
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    gpio_config(&conf);
    vTaskDelay(pdMS_TO_TICKS(10));
    bool found = gpio_get_level(NERDOCTAXE_REGULATOR_PIN);
    gpio_reset_pin(NERDOCTAXE_REGULATOR_PIN);
    if (!found) return false;

    i2c_master_bus_config_t bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = 0,
        .sda_io_num = BITAXE_COLOR_I2C_PINS.sda,
        .scl_io_num = BITAXE_COLOR_I2C_PINS.scl,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    if (i2c_new_master_bus(&bus_config, &bus) != ESP_OK) return false;

    // Fan controller and the three temperature sensors
    static const uint8_t addresses[] = {0x2E, 0x48, 0x49, 0x4A};
    for (int i = 0; found && i < ARRAY_SIZE(addresses); i++) {
        found = i2c_master_probe(bus, addresses[i], 100) == ESP_OK;
    }
    i2c_del_master_bus(bus);
    return found;
}

static void detect_board(void)
{
    if (nvs_config_has_key(NVS_CONFIG_BOARD_VERSION) || nvs_config_has_key(NVS_CONFIG_DEVICE_MODEL)) return;
    if (!is_nerdoctaxe()) return;

    ESP_LOGI(TAG, "No board version saved, recognised a NerdOctaxe Gamma Rev 3.x");
    // Known-good start values instead of whatever the previous firmware used.
    // The board version goes last: if power is lost before, this runs again.
    nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, ASIC_BM1370_NERDOCTAXE.default_frequency_mhz);
    nvs_config_set_u16(NVS_CONFIG_ASIC_VOLTAGE, ASIC_BM1370_NERDOCTAXE.default_voltage_mv);
    nvs_config_set_string(NVS_CONFIG_BOARD_VERSION, NERDOCTAXE_VERSION);

    // Another task saves them, which takes a while when it has to erase flash
    for (int i = 0; i < 100; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
        char * saved = nvs_config_get_string(NVS_CONFIG_BOARD_VERSION);
        bool done = saved && strcmp(saved, NERDOCTAXE_VERSION) == 0;
        free(saved);
        if (done) break;
    }
}

esp_err_t device_config_init(GlobalState * GLOBAL_STATE)
{
    // TODO: Read board version from eFuse

    detect_board();

    char * board_version = nvs_config_get_string(NVS_CONFIG_BOARD_VERSION);
    bool found_default = false;

    for (int i = 0 ; i < ARRAY_SIZE(default_configs); i++) {
        if (strcmp(default_configs[i].board_version, board_version) == 0) {
            GLOBAL_STATE->DEVICE_CONFIG = default_configs[i];

            ESP_LOGI(TAG, "Device Model: %s", GLOBAL_STATE->DEVICE_CONFIG.family.name);
            ESP_LOGI(TAG, "Board Version: %s", GLOBAL_STATE->DEVICE_CONFIG.board_version);
            ESP_LOGI(TAG, "ASIC: %dx %s (%d cores)", GLOBAL_STATE->DEVICE_CONFIG.family.asic_count, GLOBAL_STATE->DEVICE_CONFIG.family.asic.name, GLOBAL_STATE->DEVICE_CONFIG.family.asic.core_count);

            found_default = true;
            break;
        }
    }

    if (!found_default) {
        ESP_LOGI(TAG, "Custom Board Version: %s", board_version);

        GLOBAL_STATE->DEVICE_CONFIG.board_version = strdup(board_version);

        char * device_model = nvs_config_get_string(NVS_CONFIG_DEVICE_MODEL);

        for (int i = 0 ; i < ARRAY_SIZE(default_families); i++) {
            if (strcasecmp(default_families[i].name, device_model) == 0) {
                GLOBAL_STATE->DEVICE_CONFIG.family = default_families[i];

                ESP_LOGI(TAG, "Device Model: %s", GLOBAL_STATE->DEVICE_CONFIG.family.name);

                break;
            }
        }

        char * asic_model = nvs_config_get_string(NVS_CONFIG_ASIC_MODEL);

        for (int i = 0 ; i < ARRAY_SIZE(default_asic_configs); i++) {
            if (strcasecmp(default_asic_configs[i].name, asic_model) == 0) {
                GLOBAL_STATE->DEVICE_CONFIG.family.asic = default_asic_configs[i];

                ESP_LOGI(TAG, "ASIC: %dx %s (%d cores)", GLOBAL_STATE->DEVICE_CONFIG.family.asic_count, GLOBAL_STATE->DEVICE_CONFIG.family.asic.name, GLOBAL_STATE->DEVICE_CONFIG.family.asic.core_count);

                break;
            }
        }

        free(device_model);
        free(asic_model);
    }

    if (nvs_config_has_key(NVS_CONFIG_PLUG_SENSE)) {
        GLOBAL_STATE->DEVICE_CONFIG.plug_sense = nvs_config_get_bool(NVS_CONFIG_PLUG_SENSE);
    }
    if (nvs_config_has_key(NVS_CONFIG_ASIC_ENABLE)) {
        GLOBAL_STATE->DEVICE_CONFIG.asic_enable = nvs_config_get_bool(NVS_CONFIG_ASIC_ENABLE);
    }
    if (nvs_config_has_key(NVS_CONFIG_EMC2101)) {
        GLOBAL_STATE->DEVICE_CONFIG.EMC2101 = nvs_config_get_bool(NVS_CONFIG_EMC2101);
    }
    if (nvs_config_has_key(NVS_CONFIG_EMC2103)) {
        GLOBAL_STATE->DEVICE_CONFIG.EMC2103 = nvs_config_get_bool(NVS_CONFIG_EMC2103);
    }
    if (nvs_config_has_key(NVS_CONFIG_EMC2302)) {
        GLOBAL_STATE->DEVICE_CONFIG.EMC2302 = nvs_config_get_bool(NVS_CONFIG_EMC2302);
    }
    if (nvs_config_has_key(NVS_CONFIG_EMC_INTERNAL_TEMP)) {
        GLOBAL_STATE->DEVICE_CONFIG.emc_internal_temp = nvs_config_get_bool(NVS_CONFIG_EMC_INTERNAL_TEMP);
    }
    if (nvs_config_has_key(NVS_CONFIG_EMC_IDEALITY_FACTOR)) {
        GLOBAL_STATE->DEVICE_CONFIG.emc_ideality_factor = (uint8_t)nvs_config_get_u16(NVS_CONFIG_EMC_IDEALITY_FACTOR);
    }
    if (nvs_config_has_key(NVS_CONFIG_EMC_BETA_COMPENSATION)) {
        GLOBAL_STATE->DEVICE_CONFIG.emc_beta_compensation = (uint8_t)nvs_config_get_u16(NVS_CONFIG_EMC_BETA_COMPENSATION);
    }
    if (nvs_config_has_key(NVS_CONFIG_TEMP_OFFSET)) {
        GLOBAL_STATE->DEVICE_CONFIG.temp_offset = (int8_t)nvs_config_get_i32(NVS_CONFIG_TEMP_OFFSET);
    }
    if (nvs_config_has_key(NVS_CONFIG_DS4432U)) {
        GLOBAL_STATE->DEVICE_CONFIG.DS4432U = nvs_config_get_bool(NVS_CONFIG_DS4432U);
    }
    if (nvs_config_has_key(NVS_CONFIG_INA260)) {
        GLOBAL_STATE->DEVICE_CONFIG.INA260 = nvs_config_get_bool(NVS_CONFIG_INA260);
    }
    if (nvs_config_has_key(NVS_CONFIG_TPS546)) {
        GLOBAL_STATE->DEVICE_CONFIG.TPS546 = nvs_config_get_bool(NVS_CONFIG_TPS546);
    }
    if (nvs_config_has_key(NVS_CONFIG_TMP1075)) {
        GLOBAL_STATE->DEVICE_CONFIG.TMP1075 = nvs_config_get_bool(NVS_CONFIG_TMP1075);
    }
    if (nvs_config_has_key(NVS_CONFIG_POWER_CONSUMPTION_TARGET)) {
        GLOBAL_STATE->DEVICE_CONFIG.power_consumption_target = nvs_config_get_u16(NVS_CONFIG_POWER_CONSUMPTION_TARGET);
    }
    if (nvs_config_has_key(NVS_CONFIG_NOMINAL_VOLTAGE)) {
        GLOBAL_STATE->DEVICE_CONFIG.family.nominal_voltage = nvs_config_get_u16(NVS_CONFIG_NOMINAL_VOLTAGE);
    }

    free(board_version);

    return device_pins_init(&GLOBAL_STATE->DEVICE_CONFIG.pins);
}
