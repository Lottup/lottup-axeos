#include "esp_attr.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "lottup_rollback.h"

static const char * TAG = "lottup_rollback";

#define MAGIC          0x4C4F5454u   // "LOTT"
#define MAX_CRASHES    3
#define HEALTHY_AFTER_US (180LL * 1000000)   // 3 minutes without a crash

// Survives software resets and panics, cleared on power-on.
static RTC_NOINIT_ATTR uint32_t magic;
static RTC_NOINIT_ATTR uint32_t crash_count;

static void healthy_timer_cb(void * arg)
{
    lottup_rollback_mark_healthy();
}

static void start_healthy_timer(void)
{
    const esp_timer_create_args_t args = { .callback = healthy_timer_cb, .name = "lottup_healthy" };
    esp_timer_handle_t timer;
    if (esp_timer_create(&args, &timer) == ESP_OK) esp_timer_start_once(timer, HEALTHY_AFTER_US);
}

void lottup_rollback_check(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    if (magic != MAGIC || reason == ESP_RST_POWERON) {
        magic = MAGIC;
        crash_count = 0;
    }

    bool crashed = reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT
                || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT;
    if (!crashed) {
        crash_count = 0;
        return;
    }

    crash_count++;
    ESP_LOGW(TAG, "Crashed shortly after boot (%lu in a row)", (unsigned long) crash_count);
    if (crash_count < MAX_CRASHES) {
        start_healthy_timer();
        return;
    }

    const esp_partition_t * running = esp_ota_get_running_partition();
    const esp_partition_t * other = esp_ota_get_next_update_partition(running);
    if (!other || other == running) {
        ESP_LOGE(TAG, "No other firmware partition to go back to");
        return;
    }

    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(other, &desc) != ESP_OK) {
        // After the first update the previous firmware is still in the factory partition
        const esp_partition_t * factory = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
        if (factory && factory != running) other = factory;
    }
    if (esp_ota_get_partition_description(other, &desc) != ESP_OK) {
        ESP_LOGE(TAG, "The other partition (%s) holds no valid firmware", other->label);
        return;
    }

    ESP_LOGE(TAG, "Firmware keeps crashing, going back to %s (%s)", other->label, desc.version);
    crash_count = 0;
    if (esp_ota_set_boot_partition(other) == ESP_OK) {
        esp_restart();
    }
}

void lottup_rollback_mark_healthy(void)
{
    if (crash_count) ESP_LOGI(TAG, "Firmware looks healthy, crash counter cleared");
    crash_count = 0;
}
