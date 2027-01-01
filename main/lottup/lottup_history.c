#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "global_state.h"
#include "lottup_history.h"

static const char * TAG = "lottup_history";

#define RECORD_EVERY_S   (15 * 60)
#define SAMPLE_EVERY_S   10
#define MAX_RECORDS      (30 * 24 * 4)   // 30 days
#define OWN_MOUNT        "/lottup"
#define FILE_NAME        "/lottup_hist.bin"
#define RECORD_VERSION   1

typedef struct __attribute__((packed)) {
    uint32_t timestamp;     // unix time, 0 if the clock wasn't set yet
    float hashrate;         // GH/s
    float error_pct;
    float temp;             // ASIC °C
    float vr_temp;          // °C
    float power;            // W
    uint8_t fan_pct;
    uint8_t version;
    uint16_t reserved;
} record_t;

static GlobalState * GLOBAL_STATE;
static SemaphoreHandle_t lock;
static record_t * records;      // ring buffer in PSRAM
static int count;
static int head;                // next write position
static char path[48];
static bool persistent;
static int since_boot;          // records added since the miner started
static volatile bool ready;     // storage mounted and records loaded

static void ring_push(const record_t * r)
{
    records[head] = *r;
    head = (head + 1) % MAX_RECORDS;
    if (count < MAX_RECORDS) count++;
}

static const record_t * ring_get(int i)  // 0 = oldest
{
    int start = (head - count + MAX_RECORDS) % MAX_RECORDS;
    return &records[(start + i) % MAX_RECORDS];
}

static void mount_storage(void)
{
    if (GLOBAL_STATE->filesystem_is_available) {
        // AxeOS already mounted the www partition at "/" for a custom web UI.
        snprintf(path, sizeof(path), "%s", FILE_NAME);
        persistent = true;
        return;
    }
    // AxeOS is embedded in the app, so nothing fills the www partition any more
    // and it can be empty. Format it then: a partition that doesn't mount holds
    // nothing that could still be read.
    esp_vfs_spiffs_conf_t conf = {
        .base_path = OWN_MOUNT,
        .partition_label = NULL,
        .max_files = 2,
        .format_if_mount_failed = true,
    };
    esp_err_t err = esp_vfs_spiffs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "No flash storage for history (%s), keeping it in memory only", esp_err_to_name(err));
        return;
    }
    snprintf(path, sizeof(path), OWN_MOUNT "%s", FILE_NAME);
    persistent = true;
}

static void load(void)
{
    FILE * f = fopen(path, "rb");
    if (!f) return;
    record_t r;
    while (fread(&r, sizeof(r), 1, f) == 1) {
        if (r.version == RECORD_VERSION) ring_push(&r);
    }
    fclose(f);
    ESP_LOGI(TAG, "Loaded %d history records", count);
}

static void save(const record_t * r)
{
    if (!persistent) return;

    struct stat st;
    bool too_big = stat(path, &st) == 0 && st.st_size >= (long) (sizeof(record_t) * MAX_RECORDS * 3 / 2);

    if (too_big) {
        // Rewrite with just the records in memory (the last 30 days).
        FILE * f = fopen(path, "wb");
        if (!f) return;
        for (int i = 0; i < count; i++) fwrite(ring_get(i), sizeof(record_t), 1, f);
        fclose(f);
        return;
    }

    FILE * f = fopen(path, "ab");
    if (!f) {
        ESP_LOGW(TAG, "Could not open %s for writing", path);
        return;
    }
    fwrite(r, sizeof(*r), 1, f);
    fclose(f);
}

static void history_task(void * arg)
{
    mount_storage();
    xSemaphoreTake(lock, portMAX_DELAY);
    load();
    ready = true;
    xSemaphoreGive(lock);

    double hr = 0, err = 0, temp = 0, vr = 0, power = 0, fan = 0;
    int samples = 0;
    int elapsed = 0;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_EVERY_S * 1000));
        elapsed += SAMPLE_EVERY_S;

        PowerManagementModule * pm = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
        if (GLOBAL_STATE->ASIC_initalized && pm->chip_temp_avg > 0) {
            hr += GLOBAL_STATE->SYSTEM_MODULE.current_hashrate;
            err += GLOBAL_STATE->SYSTEM_MODULE.error_percentage;
            temp += pm->chip_temp_avg;
            vr += pm->vr_temp;
            power += pm->power;
            fan += pm->fan_perc;
            samples++;
        }

        if (elapsed < RECORD_EVERY_S) continue;
        elapsed = 0;

        record_t r = {
            .timestamp = time(NULL) > 1600000000 ? (uint32_t) time(NULL) : 0,
            .version = RECORD_VERSION,
        };
        if (samples > 0) {
            r.hashrate = hr / samples;
            r.error_pct = err / samples;
            r.temp = temp / samples;
            r.vr_temp = vr / samples;
            r.power = power / samples;
            r.fan_pct = (uint8_t) (fan / samples);
        }
        hr = err = temp = vr = power = fan = 0;
        samples = 0;

        xSemaphoreTake(lock, portMAX_DELAY);
        ring_push(&r);
        since_boot++;
        save(&r);
        xSemaphoreGive(lock);
    }
}

time_t lottup_history_on_until(void)
{
    time_t until = 0;
    int untimed = 0;    // records from before the clock was set also mean it was on
    if (!records || !lock) return 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = count - 1 - since_boot; i >= 0 && !until; i--) {
        const record_t * r = ring_get(i);
        if (r->timestamp) until = (time_t) r->timestamp + untimed * RECORD_EVERY_S;
        else untimed++;
    }
    xSemaphoreGive(lock);
    return until;
}

bool lottup_history_file(const char * name, char * out, size_t len)
{
    out[0] = '\0';
    if (!ready) return false;
    if (persistent) snprintf(out, len, "%s/%s", GLOBAL_STATE->filesystem_is_available ? "" : OWN_MOUNT, name);
    return true;
}

void lottup_history_start(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    lock = xSemaphoreCreateMutex();
    records = heap_caps_calloc(MAX_RECORDS, sizeof(record_t), MALLOC_CAP_SPIRAM);
    if (!lock || !records) {
        ESP_LOGE(TAG, "Out of memory");
        return;
    }
    // Internal RAM stack: this task reads/writes flash (NVS, SPIFFS), which
    // is not allowed from a task whose stack lives in PSRAM.
    if (xTaskCreate(history_task, "lottup history", 4096, NULL, 1, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Error creating history task");
    }
}

bool lottup_history_stats(time_t since, float (*price_at)(time_t when), lottup_history_stats_t * out)
{
    memset(out, 0, sizeof(*out));
    if (!records || !lock) return false;

    double hr = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < count; i++) {
        const record_t * r = ring_get(i);
        if (!r->timestamp || (time_t) r->timestamp < since) continue;
        out->records++;
        double kwh = r->power * RECORD_EVERY_S / 3600.0 / 1000.0;
        out->kwh += kwh;
        if (price_at) out->cost += kwh * price_at((time_t) r->timestamp);
        if (r->hashrate > 0) {
            out->mining_records++;
            hr += r->hashrate;
        }
    }
    xSemaphoreGive(lock);

    if (out->mining_records) out->avg_hashrate = hr / out->mining_records;
    return out->records > 0;
}

static double round_to(double value, int steps)
{
    return (int64_t) (value * steps + 0.5) / (double) steps;
}

cJSON * lottup_history_period_json(uint32_t from, uint32_t to)
{
    cJSON * root = cJSON_CreateObject();
    if (!root || !records || !lock) return root;

    double hr = 0, err = 0, temp = 0, vr = 0, power = 0, fan = 0;
    int n = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < count; i++) {
        const record_t * r = ring_get(i);
        // A record covers the 15 minutes before its time: only whole ones count
        if (!r->timestamp || r->timestamp > to || r->timestamp < (int64_t) from + RECORD_EVERY_S || r->hashrate <= 0) continue;
        hr += r->hashrate;
        err += r->error_pct;
        temp += r->temp;
        vr += r->vr_temp;
        power += r->power;
        fan += r->fan_pct;
        n++;
    }
    xSemaphoreGive(lock);

    cJSON_AddNumberToObject(root, "records", n);
    cJSON_AddNumberToObject(root, "intervalSeconds", RECORD_EVERY_S);
    if (!n) return root;
    cJSON_AddNumberToObject(root, "hashrate", round_to(hr / n, 10));
    cJSON_AddNumberToObject(root, "errorPercentage", round_to(err / n, 100));
    cJSON_AddNumberToObject(root, "temp", round_to(temp / n, 10));
    cJSON_AddNumberToObject(root, "vrTemp", round_to(vr / n, 10));
    cJSON_AddNumberToObject(root, "power", round_to(power / n, 10));
    cJSON_AddNumberToObject(root, "fanspeed", round_to(fan / n, 10));
    return root;
}

int lottup_history_fan_per_watt(time_t since, double * fan_per_watt, double * avg_fan)
{
    *fan_per_watt = 0;
    *avg_fan = 0;
    if (!records || !lock) return 0;
    double fpw = 0, fan = 0;
    int n = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < count; i++) {
        const record_t * r = ring_get(i);
        if (!r->timestamp || (time_t) r->timestamp < since || r->hashrate <= 0 || r->power < 5) continue;
        fpw += r->fan_pct / r->power;
        fan += r->fan_pct;
        n++;
    }
    xSemaphoreGive(lock);
    if (n) {
        *fan_per_watt = fpw / n;
        *avg_fan = fan / n;
    }
    return n;
}

// The samples since the last record are lost in a restart, so a gap up to this
// long is a restart and not time spent switched off.
#define RESTART_GAP_S (RECORD_EVERY_S + 60)

typedef struct {
    int64_t off, longest;
    int times;
} off_time_t;

static void add_off(off_time_t * o, int64_t seconds)
{
    if (seconds <= RESTART_GAP_S) return;
    o->off += seconds;
    o->times++;
    if (seconds > o->longest) o->longest = seconds;
}

cJSON * lottup_history_lost_json(uint32_t hours)
{
    cJSON * root = cJSON_CreateObject();
    int64_t now = time(NULL);
    if (!root || !records || !lock || now < 1600000000) return root;

    int64_t since = now - (int64_t) hours * 3600;
    int64_t start = 0, prev = 0, idle = 0;
    int untimed = 0, untimed_idle = 0, mining = 0;
    double hr = 0;
    off_time_t off = {0};

    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < count; i++) {
        const record_t * r = ring_get(i);
        int64_t t = r->timestamp;
        if (!t) {   // the clock wasn't set yet, but the miner was on
            untimed++;
            if (r->hashrate <= 0) untimed_idle++;
            continue;
        }
        if (t > now) continue;
        if (t > since) {
            int64_t from = prev ? prev : t - RECORD_EVERY_S;
            if (from < since) from = since;
            if (!start) start = from;
            if (t > from) {
                add_off(&off, t - from - (int64_t) (untimed + 1) * RECORD_EVERY_S);
                if (prev) idle += (int64_t) untimed_idle * RECORD_EVERY_S;
                if (r->hashrate > 0) {
                    hr += r->hashrate;
                    mining++;
                } else {
                    idle += t - from < RECORD_EVERY_S ? t - from : RECORD_EVERY_S;
                }
            }
        }
        prev = t;
        untimed = untimed_idle = 0;
    }
    xSemaphoreGive(lock);
    if (!start) {
        if (!prev) return root;
        start = since;          // nothing recorded in the whole period
    }

    // Back on after being off, with the first new record still to come
    int64_t last = prev > since ? prev : since;
    add_off(&off, now - last - esp_timer_get_time() / 1000000);

    cJSON_AddNumberToObject(root, "seconds", (double) (now - start));
    cJSON_AddNumberToObject(root, "offSeconds", (double) off.off);
    cJSON_AddNumberToObject(root, "offTimes", off.times);
    cJSON_AddNumberToObject(root, "longestOffSeconds", (double) off.longest);
    cJSON_AddNumberToObject(root, "idleSeconds", (double) idle);
    cJSON_AddNumberToObject(root, "hashrate", mining ? (int) (hr / mining * 10) / 10.0 : 0);
    return root;
}

cJSON * lottup_history_json(uint32_t hours, uint32_t max_points)
{
    cJSON * root = cJSON_CreateObject();
    if (!root) return NULL;
    if (!records || !lock) return root;

    xSemaphoreTake(lock, portMAX_DELAY);

    int wanted = (int) (hours * 3600 / RECORD_EVERY_S);
    if (wanted <= 0 || wanted > count) wanted = count;
    int first = count - wanted;
    int step = max_points > 0 && (uint32_t) wanted > max_points ? (wanted + max_points - 1) / max_points : 1;

    cJSON_AddNumberToObject(root, "intervalSeconds", RECORD_EVERY_S * step);
    cJSON_AddBoolToObject(root, "persistent", persistent);
    cJSON * ts = cJSON_AddArrayToObject(root, "timestamp");
    cJSON * hr = cJSON_AddArrayToObject(root, "hashrate");
    cJSON * er = cJSON_AddArrayToObject(root, "errorPercentage");
    cJSON * tp = cJSON_AddArrayToObject(root, "temp");
    cJSON * vr = cJSON_AddArrayToObject(root, "vrTemp");
    cJSON * pw = cJSON_AddArrayToObject(root, "power");
    cJSON * fn = cJSON_AddArrayToObject(root, "fanspeed");

    for (int i = first; i < count; i += step) {
        int n = 0;
        double a_hr = 0, a_er = 0, a_tp = 0, a_vr = 0, a_pw = 0, a_fn = 0;
        uint32_t t = 0;
        for (int j = i; j < i + step && j < count; j++) {
            const record_t * r = ring_get(j);
            t = r->timestamp;
            a_hr += r->hashrate; a_er += r->error_pct; a_tp += r->temp;
            a_vr += r->vr_temp; a_pw += r->power; a_fn += r->fan_pct;
            n++;
        }
        cJSON_AddItemToArray(ts, cJSON_CreateNumber(t));
        cJSON_AddItemToArray(hr, cJSON_CreateNumber((int) (a_hr / n * 10) / 10.0));
        cJSON_AddItemToArray(er, cJSON_CreateNumber((int) (a_er / n * 100) / 100.0));
        cJSON_AddItemToArray(tp, cJSON_CreateNumber((int) (a_tp / n * 10) / 10.0));
        cJSON_AddItemToArray(vr, cJSON_CreateNumber((int) (a_vr / n * 10) / 10.0));
        cJSON_AddItemToArray(pw, cJSON_CreateNumber((int) (a_pw / n * 10) / 10.0));
        cJSON_AddItemToArray(fn, cJSON_CreateNumber((int) (a_fn / n)));
    }

    xSemaphoreGive(lock);
    return root;
}
