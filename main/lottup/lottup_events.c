#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "global_state.h"
#include "lottup_api.h"
#include "lottup_config.h"
#include "lottup_events.h"
#include "lottup_history.h"
#include "nvs_config.h"

static const char * TAG = "lottup_events";

#define KEY_VERSION     "ev_ver"        // firmware that ran last time
#define MAX_EVENTS      200
#define MAX_WAITING     32              // events from before the clock was set
#define FILE_NAME       "lottup_evt2.bin"
#define OLD_FILE_NAME   "lottup_evts.bin"   // version 1, without the setting fields
#define EVENT_VERSION   2
#define SETTINGS_EVERY  3               // ticks, so every 15 seconds
#define HOLD_US         (30LL * 1000000)    // shorter blips aren't worth noting
#define STORAGE_WAIT_US (120LL * 1000000)
#define MIN_OFF_S       (31 * 60)       // records are 15 minutes apart, so a restart can look this long

typedef struct __attribute__((packed)) {
    uint32_t timestamp;
    uint8_t type;           // lottup_event_t
    uint8_t version;
    uint8_t reason;         // esp_reset_reason_t, for a boot
    uint8_t reserved;
    uint32_t off_seconds;   // how long the miner was off before a boot, 0 = not long
    char text[28];          // firmware version, for an update
} event_v1_t;

// Starts like version 1, so an old diary can be read into it.
typedef struct __attribute__((packed)) {
    uint32_t timestamp;
    uint8_t type;
    uint8_t version;
    uint8_t reason;
    uint8_t reserved;
    uint32_t off_seconds;
    char text[28];
    char name[40];          // a changed setting, like "pools 0.stratumURL"
    char from[24];          // its value before and after; both empty for a secret
    char to[24];
} event_t;

typedef struct {
    event_t event;
    int64_t at_us;
} waiting_t;

// A tuning event has one long text: it uses the room of text, name, from and to together.
#define LONG_TEXT_AT    offsetof(event_t, text)
#define LONG_TEXT_ROOM  (sizeof(event_t) - LONG_TEXT_AT)
#define MAX_NOTES       6

static struct {
    char text[LONG_TEXT_ROOM];
    int64_t at_us;
} notes[MAX_NOTES];             // from other tasks, picked up by the tick
static int note_count;

// Follows one condition and notes when it starts and ends.
typedef struct {
    lottup_event_t starts, ends;
    int64_t hold_us;
    bool noted, seen;
    int64_t since;
} watch_t;

enum { W_POOLS, W_FALLBACK, W_PAUSED, W_HOT, W_FAULT, W_WIFI, W_COUNT };

static watch_t watches[W_COUNT] = {
    [W_POOLS]    = { LOTTUP_EV_POOLS_DOWN,  LOTTUP_EV_POOLS_UP,   HOLD_US },
    [W_FALLBACK] = { LOTTUP_EV_BACKUP_POOL, LOTTUP_EV_MAIN_POOL,  HOLD_US },
    [W_PAUSED]   = { LOTTUP_EV_PAUSED,      LOTTUP_EV_RESUMED,    HOLD_US },
    [W_HOT]      = { LOTTUP_EV_OVERHEATED,  LOTTUP_EV_COOLED,     0 },
    [W_FAULT]    = { LOTTUP_EV_FAULT,       LOTTUP_EV_FAULT_GONE, 0 },
    [W_WIFI]     = { LOTTUP_EV_WIFI_DOWN,   LOTTUP_EV_WIFI_UP,    HOLD_US },
};

static GlobalState * GLOBAL_STATE;
static SemaphoreHandle_t lock;
static event_t * events;        // ring buffer in PSRAM
static int count;
static int head;                // next write position
static char path[48];
static bool loaded;
static waiting_t waiting[MAX_WAITING];
static int waiting_count;

static void ring_push(const event_t * e)
{
    events[head] = *e;
    head = (head + 1) % MAX_EVENTS;
    if (count < MAX_EVENTS) count++;
}

static const event_t * ring_get(int i)  // 0 = oldest
{
    return &events[(head - count + i + MAX_EVENTS) % MAX_EVENTS];
}

static void save_all(void)
{
    FILE * f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < count; i++) fwrite(ring_get(i), sizeof(event_t), 1, f);
    fclose(f);
}

static void load(void)
{
    if (!path[0]) return;
    event_t e;
    FILE * f = fopen(path, "rb");
    if (f) {
        xSemaphoreTake(lock, portMAX_DELAY);
        while (fread(&e, sizeof(e), 1, f) == 1) {
            if (e.version == EVENT_VERSION) ring_push(&e);
        }
        xSemaphoreGive(lock);
        fclose(f);
        return;
    }
    // The diary of an earlier version: bring it along once
    char old[48];
    if (!lottup_history_file(OLD_FILE_NAME, old, sizeof(old)) || !(f = fopen(old, "rb"))) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    memset(&e, 0, sizeof(e));
    while (fread(&e, sizeof(event_v1_t), 1, f) == 1) {
        if (e.version != 1) continue;
        e.version = EVENT_VERSION;
        ring_push(&e);
    }
    xSemaphoreGive(lock);
    fclose(f);
    save_all();
    remove(old);
}

static void save(const event_t * e)
{
    if (!path[0]) return;
    struct stat st;
    // Now and then, rewrite it with just the events in memory
    bool too_big = stat(path, &st) == 0 && st.st_size >= (long) (sizeof(event_t) * MAX_EVENTS * 3 / 2);
    if (too_big) {
        save_all();
        return;
    }
    FILE * f = fopen(path, "ab");
    if (!f) {
        ESP_LOGW(TAG, "Could not open %s for writing", path);
        return;
    }
    fwrite(e, sizeof(*e), 1, f);
    fclose(f);
}

static void add_at(event_t e, int64_t at_us)
{
    if (!events || waiting_count == MAX_WAITING) return;
    e.version = EVENT_VERSION;
    waiting[waiting_count++] = (waiting_t) { e, at_us };
}

void lottup_events_add(lottup_event_t type)
{
    add_at((event_t) { .type = type }, esp_timer_get_time());
}

void lottup_events_note_tuning(const char * text)
{
    if (!events) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    if (note_count < MAX_NOTES) {
        strlcpy(notes[note_count].text, text, sizeof(notes[note_count].text));
        notes[note_count++].at_us = esp_timer_get_time();
    }
    xSemaphoreGive(lock);
}

static void take_notes(void)
{
    static event_t e;
    for (;;) {
        int64_t at_us;
        xSemaphoreTake(lock, portMAX_DELAY);
        bool any = note_count > 0;
        if (any) {
            memset(&e, 0, sizeof(e));
            e.type = LOTTUP_EV_TUNING;
            memcpy((char *) &e + LONG_TEXT_AT, notes[0].text, LONG_TEXT_ROOM);
            at_us = notes[0].at_us;
            memmove(&notes[0], &notes[1], sizeof(notes[0]) * (size_t) --note_count);
        }
        xSemaphoreGive(lock);
        if (!any) return;
        add_at(e, at_us);
    }
}

// Events wait here until the clock is set and the storage is ready.
static void write_waiting(int64_t now_us)
{
    if (!waiting_count) return;
    time_t now = time(NULL);
    if (now < 1600000000) return;
    if (!loaded) {
        if (!lottup_history_file(FILE_NAME, path, sizeof(path)) && now_us < STORAGE_WAIT_US) return;
        load();
        loaded = true;
    }

    for (int i = 0; i < waiting_count; i++) {
        event_t * e = &waiting[i].event;
        time_t when = now - (now_us - waiting[i].at_us) / 1000000;
        e->timestamp = (uint32_t) when;
        if (e->type == LOTTUP_EV_BOOT) {
            time_t last = lottup_history_on_until();
            if (last && when - last >= MIN_OFF_S) e->off_seconds = (uint32_t) (when - last);
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        ring_push(e);
        xSemaphoreGive(lock);
        save(e);
    }
    waiting_count = 0;
}

// ---------------------------------------------------------------------------
// Changed settings. Instead of a hook in every place that can change one (the
// pages, a restored backup, autotune, the schedule), the settings are compared
// with what they were a moment ago.
// ---------------------------------------------------------------------------

static cJSON * settings_before;

static bool is_secret(const char * name)
{
    for (const char * p = name; *p; p++) {
        if (strncasecmp(p, "pass", 4) == 0 || strncasecmp(p, "token", 5) == 0) return true;
    }
    return false;
}

static void value_text(const cJSON * v, char * out, size_t len)
{
    if (cJSON_IsString(v)) strlcpy(out, v->valuestring, len);
    else if (cJSON_IsNumber(v)) snprintf(out, len, "%.10g", v->valuedouble);
    else if (cJSON_IsBool(v)) strlcpy(out, cJSON_IsTrue(v) ? "on" : "off", len);
    else out[0] = '\0';
}

static void note_setting(const char * name, const cJSON * from, const cJSON * to, int64_t now)
{
    event_t e = { .type = LOTTUP_EV_SETTING };
    strlcpy(e.name, name, sizeof(e.name));
    if (!is_secret(name)) {
        value_text(from, e.from, sizeof(e.from));
        value_text(to, e.to, sizeof(e.to));
    }
    add_at(e, now);
}

// In a list, an item with an "id" (a pool) is the one with that id before.
static const cJSON * same_item(const cJSON * before, const cJSON * item, int index)
{
    const cJSON * id = cJSON_GetObjectItem(item, "id");
    if (!cJSON_IsNumber(id)) return cJSON_GetArrayItem(before, index);
    const cJSON * b;
    cJSON_ArrayForEach(b, before) {
        const cJSON * other = cJSON_GetObjectItem(b, "id");
        if (cJSON_IsNumber(other) && other->valueint == id->valueint) return b;
    }
    return NULL;
}

static void compare(const cJSON * before, const cJSON * after, const char * prefix, int64_t now)
{
    const cJSON * a;
    int index = 0;
    cJSON_ArrayForEach(a, after) {
        char name[64];
        const cJSON * b;
        if (cJSON_IsArray(after)) {
            const cJSON * id = cJSON_GetObjectItem(a, "id");
            b = same_item(before, a, index);
            snprintf(name, sizeof(name), "%s %d", prefix, cJSON_IsNumber(id) ? id->valueint : index);
            index++;
        } else {
            b = cJSON_GetObjectItem(before, a->string);
            snprintf(name, sizeof(name), "%s%s%s", prefix, prefix[0] ? "." : "", a->string);
        }
        if (cJSON_IsObject(a) || cJSON_IsArray(a)) {
            compare(b, a, name, now);
        } else if (a->string && strcmp(a->string, "id") == 0) {
            // which item it is, not a setting
        } else if (!cJSON_Compare(a, b, true)) {
            note_setting(name, b, a, now);
        }
    }
}

static void check_settings(int64_t now)
{
    // Autotune tries many settings: note where it ended up, not every step
    if (settings_before && nvs_config_get_bool(NVS_CONFIG_AUTOTUNE_ACTIVE)) return;
    cJSON * after = lottup_api_settings_snapshot();
    if (!after) return;
    if (settings_before) {
        // Only the settings: the rest of a backup is when and by what it was made
        static const char * const parts[] = { "settings", "lottup", "keepTuned" };
        for (int i = 0; i < 3; i++) {
            const cJSON * a = cJSON_GetObjectItem(after, parts[i]);
            const cJSON * b = cJSON_GetObjectItem(settings_before, parts[i]);
            if (cJSON_IsObject(a)) compare(b, a, "", now);
            else if (a && !cJSON_Compare(a, b, true)) note_setting(parts[i], b, a, now);
        }
        cJSON_Delete(settings_before);
    }
    settings_before = after;
}

static bool current_value(int w)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    switch (w) {
        case W_POOLS:    return sys->pools_unavailable;
        case W_FALLBACK: return sys->is_using_fallback;
        case W_PAUSED:   return sys->mining_paused;
        case W_HOT:      return sys->overheat_mode;
        case W_FAULT:    return sys->hardware_fault;
        default:         return !sys->is_connected;
    }
}

void lottup_events_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    lock = xSemaphoreCreateMutex();
    if (lock) events = heap_caps_calloc(MAX_EVENTS, sizeof(event_t), MALLOC_CAP_SPIRAM);
    if (!events) {
        ESP_LOGE(TAG, "Out of memory");
        return;
    }
    // What's already going on at boot isn't news
    for (int w = 0; w < W_COUNT; w++) watches[w].noted = watches[w].seen = current_value(w);

    add_at((event_t) { .type = LOTTUP_EV_BOOT, .reason = esp_reset_reason() }, 0);

    char before[32];
    const char * version = esp_app_get_description()->version;
    lottup_config_get_str(KEY_VERSION, before, sizeof(before), "");
    if (strcmp(before, version) != 0) {
        lottup_config_set_str(KEY_VERSION, version);
        event_t e = { .type = LOTTUP_EV_UPDATED };
        strlcpy(e.text, version, sizeof(e.text));
        if (before[0]) add_at(e, 0);
    }
}

void lottup_events_tick(int64_t now)
{
    if (!events) return;
    static int ticks;
    if (ticks++ % SETTINGS_EVERY == 0) check_settings(now);
    take_notes();
    for (int i = 0; i < W_COUNT; i++) {
        watch_t * w = &watches[i];
        bool value = current_value(i);
        if (value != w->seen) {
            w->seen = value;
            w->since = now;
        }
        if (w->seen != w->noted && now - w->since >= w->hold_us) {
            w->noted = w->seen;
            add_at((event_t) { .type = w->seen ? w->starts : w->ends }, w->since);
        }
    }
    write_waiting(now);
}

static const char * type_name(uint8_t type)
{
    switch (type) {
        case LOTTUP_EV_BOOT:         return "boot";
        case LOTTUP_EV_UPDATED:      return "updated";
        case LOTTUP_EV_BACKUP_POOL:  return "backupPool";
        case LOTTUP_EV_MAIN_POOL:    return "mainPool";
        case LOTTUP_EV_POOLS_DOWN:   return "poolsDown";
        case LOTTUP_EV_POOLS_UP:     return "poolsUp";
        case LOTTUP_EV_PAUSED:       return "paused";
        case LOTTUP_EV_RESUMED:      return "resumed";
        case LOTTUP_EV_OVERHEATED:   return "overheated";
        case LOTTUP_EV_COOLED:       return "cooled";
        case LOTTUP_EV_FAULT:        return "fault";
        case LOTTUP_EV_FAULT_GONE:   return "faultGone";
        case LOTTUP_EV_WIFI_DOWN:    return "wifiDown";
        case LOTTUP_EV_WIFI_UP:      return "wifiUp";
        case LOTTUP_EV_LOW_HASHRATE: return "lowHashrate";
        case LOTTUP_EV_NO_SHARES:    return "noShares";
        case LOTTUP_EV_SETTING:      return "setting";
        case LOTTUP_EV_TUNING:       return "tuning";
        default:                     return "unknown";
    }
}

static const char * reason_name(uint8_t reason)
{
    switch (reason) {
        case ESP_RST_POWERON:  return "power";
        case ESP_RST_SW:       return "restart";
        case ESP_RST_PANIC:    return "crash";
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT:      return "hung";
        case ESP_RST_BROWNOUT: return "brownout";
        default:               return "other";
    }
}

cJSON * lottup_events_json(void)
{
    cJSON * root = cJSON_CreateObject();
    cJSON * list = root ? cJSON_AddArrayToObject(root, "events") : NULL;
    if (!list || !events) return root;

    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = count - 1; i >= 0; i--) {
        const event_t * e = ring_get(i);
        cJSON * item = cJSON_CreateObject();
        if (!item) break;
        cJSON_AddNumberToObject(item, "time", e->timestamp);
        cJSON_AddStringToObject(item, "type", type_name(e->type));
        if (e->type == LOTTUP_EV_BOOT) {
            cJSON_AddStringToObject(item, "reason", reason_name(e->reason));
            cJSON_AddNumberToObject(item, "offSeconds", e->off_seconds);
        }
        if (e->type == LOTTUP_EV_TUNING) {
            char text[LONG_TEXT_ROOM + 1] = "";
            memcpy(text, (const char *) e + LONG_TEXT_AT, LONG_TEXT_ROOM);
            cJSON_AddStringToObject(item, "text", text);
        } else if (e->text[0]) {
            cJSON_AddStringToObject(item, "text", e->text);
        }
        if (e->type == LOTTUP_EV_SETTING) {
            cJSON_AddStringToObject(item, "name", e->name);
            cJSON_AddStringToObject(item, "from", e->from);
            cJSON_AddStringToObject(item, "to", e->to);
        }
        cJSON_AddItemToArray(list, item);
    }
    xSemaphoreGive(lock);
    return root;
}
