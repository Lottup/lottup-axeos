#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "global_state.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_payout.h"

static const char * TAG = "lottup_payout";

#define KEY_ON        "po_on"
#define KEY_MIN_PCT   "po_min"       // share of the reward that must be yours
#define KEY_PAUSE     "po_pause"     // pause mining when the check fails

#define DEFAULT_MIN_PCT   95         // leaves room for a small pool fee (CKPool takes 2%)
#define CONFIRM_JOBS      2          // failures in a row before acting
#define REALERT_S         3600

typedef enum { PO_UNKNOWN = 0, PO_OK, PO_FAIL, PO_NOT_APPLICABLE, PO_DECODE_OFF } po_state_t;

static GlobalState * GLOBAL_STATE;

static struct {
    po_state_t state;
    float user_pct;
    char pool[64];
    char detail[128];
    uint64_t last_total;
    int last_count;
    char last_first_addr[16];
    int fails;
    int64_t last_alert;
    bool paused_by_us;
} po;

void lottup_payout_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

// Pools that pay many miners or the pool itself from the coinbase, by design.
static bool is_shared_pool(const char * host)
{
    static const char * shared[] = {
        "mine.ocean.xyz", "nicehash", "braiins", "slushpool", "f2pool", "antpool", "viabtc",
        "foundry", "luxor", "poolin", "binance", "emcd", "kano", "spiderpool", "secpool", NULL,
    };
    for (int i = 0; shared[i]; i++) {
        if (strstr(host, shared[i])) return true;
    }
    return false;
}

// A Bitcoin address (mainnet or testnet), before any ".worker" suffix.
static bool user_address(const char * user, char * out, size_t len)
{
    if (!user) return false;
    size_t n = strcspn(user, ".");
    if (n == 0 || n >= len) return false;
    memcpy(out, user, n);
    out[n] = '\0';
    bool bech32 = strncasecmp(out, "bc1", 3) == 0 || strncasecmp(out, "tb1", 3) == 0 || strncasecmp(out, "bcrt1", 5) == 0;
    bool legacy = (out[0] == '1' || out[0] == '3' || out[0] == 'm' || out[0] == 'n' || out[0] == '2') && n >= 26 && n <= 35;
    return (bech32 && n >= 14) || legacy;
}

static void set_state(po_state_t state, const char * detail)
{
    po.state = state;
    strlcpy(po.detail, detail, sizeof(po.detail));
}

static void act_on_failure(int64_t now, const char * pool, float pct, const char * other)
{
    bool pause = lottup_config_get_bool(KEY_PAUSE, false);
    if (now - po.last_alert > (int64_t) REALERT_S * 1000000 || po.last_alert == 0) {
        po.last_alert = now;
        char msg[300];
        snprintf(msg, sizeof(msg),
                 "The work from %.48s would pay only %.1f%% of a found block to your address%s%.60s. %s",
                 pool, pct, other[0] ? ". Largest other payout: " : "", other,
                 pause ? "Mining is paused until this is fixed." : "Check your pool settings, a block found now would not be yours.");
        lottup_alerts_send(LOTTUP_ALERT_URGENT, "Payout check failed", msg);
    }
    if (pause && !GLOBAL_STATE->SYSTEM_MODULE.mining_paused) {
        ESP_LOGW(TAG, "Pausing mining: payout check failed");
        GLOBAL_STATE->SYSTEM_MODULE.mining_paused = true;
        po.paused_by_us = true;
    }
}

void lottup_payout_tick(int64_t now)
{
    if (!GLOBAL_STATE) return;
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;

    if (!lottup_config_get_bool(KEY_ON, true)) {
        set_state(PO_UNKNOWN, "Off");
        return;
    }

    uint16_t idx = sys->is_using_fallback ? sys->secondary_pool_index : sys->primary_pool_index;
    if (idx >= MAX_POOLS) return;
    PoolConfig * pool = &sys->pools[idx];
    snprintf(po.pool, sizeof(po.pool), "%s", pool->url ? pool->url : "?");

    char addr[96];
    if (!user_address(pool->user, addr, sizeof(addr))) {
        set_state(PO_NOT_APPLICABLE, "The pool user isn't a Bitcoin address, so this pool pays an account, not the coinbase");
        return;
    }
    if (is_shared_pool(po.pool)) {
        set_state(PO_NOT_APPLICABLE, "Shared pool: the coinbase pays the pool or many miners by design");
        return;
    }
    if (!pool->decode_coinbase_tx) {
        set_state(PO_DECODE_OFF, "Turn on \"Decode coinbase\" for this pool to check payouts");
        return;
    }

    // Only look again when the pool sent a different coinbase.
    uint64_t total = GLOBAL_STATE->coinbase_value_total_satoshis;
    int count = GLOBAL_STATE->coinbase_output_count;
    if (total == 0 || count <= 0) return;
    if (total == po.last_total && count == po.last_count
        && strncmp(po.last_first_addr, GLOBAL_STATE->coinbase_outputs[0].address, sizeof(po.last_first_addr) - 1) == 0) return;
    po.last_total = total;
    po.last_count = count;
    strlcpy(po.last_first_addr, GLOBAL_STATE->coinbase_outputs[0].address, sizeof(po.last_first_addr));

    // Count only outputs that decode to exactly this address. (The stock check
    // would also count outputs it couldn't decode at all.)
    uint64_t mine = 0, biggest_other = 0;
    char other[64] = "";
    for (int i = 0; i < count && i < MAX_COINBASE_TX_OUTPUTS; i++) {
        const coinbase_output_t * o = &GLOBAL_STATE->coinbase_outputs[i];
        if (o->value_satoshis == 0) continue;   // OP_RETURN, witness commitment
        if (o->address[0] && strcmp(o->address, addr) == 0) {
            mine += o->value_satoshis;
        } else if (o->value_satoshis > biggest_other) {
            biggest_other = o->value_satoshis;
            snprintf(other, sizeof(other), "%s", o->address[0] ? o->address : "an address that couldn't be read");
        }
    }

    po.user_pct = 100.0f * (float) mine / (float) total;
    float min_pct = lottup_config_get_u16(KEY_MIN_PCT, DEFAULT_MIN_PCT);
    char detail[128];

    if (po.user_pct >= min_pct) {
        po.fails = 0;
        snprintf(detail, sizeof(detail), "%.1f%% of a found block would go to your address", po.user_pct);
        set_state(PO_OK, detail);
        if (po.paused_by_us) {
            po.paused_by_us = false;
            sys->mining_paused = false;
            lottup_alerts_send(LOTTUP_ALERT_INFO, "Payout check OK again", "The pool pays your address again. Mining resumed.");
            ESP_LOGI(TAG, "Payout check OK again, mining resumed");
        }
        return;
    }

    po.fails++;
    snprintf(detail, sizeof(detail), "Only %.1f%% of a found block would go to your address", po.user_pct);
    set_state(PO_FAIL, detail);
    ESP_LOGW(TAG, "%s (pool %s, job %d in a row)", detail, po.pool, po.fails);
    if (po.fails >= CONFIRM_JOBS) act_on_failure(now, po.pool, po.user_pct, other);
}

void lottup_payout_settings_json(cJSON * root)
{
    static const char * names[] = { "unknown", "ok", "fail", "n/a", "decodeOff" };
    cJSON * p = cJSON_AddObjectToObject(root, "payout");
    cJSON_AddBoolToObject(p, "enabled", lottup_config_get_bool(KEY_ON, true));
    cJSON_AddNumberToObject(p, "minPercent", lottup_config_get_u16(KEY_MIN_PCT, DEFAULT_MIN_PCT));
    cJSON_AddBoolToObject(p, "pauseOnFail", lottup_config_get_bool(KEY_PAUSE, false));
    cJSON_AddStringToObject(p, "state", names[po.state]);
    cJSON_AddStringToObject(p, "detail", po.detail);
    cJSON_AddStringToObject(p, "pool", po.pool);
}

bool lottup_payout_apply_json(cJSON * root)
{
    cJSON * p = cJSON_GetObjectItem(root, "payout");
    if (!cJSON_IsObject(p)) return true;
    cJSON * min = cJSON_GetObjectItem(p, "minPercent");
    if (cJSON_IsNumber(min) && (min->valueint < 50 || min->valueint > 100)) return false;
    if (cJSON_IsNumber(min)) lottup_config_set_u16(KEY_MIN_PCT, min->valueint);
    cJSON * on = cJSON_GetObjectItem(p, "enabled");
    if (cJSON_IsBool(on)) lottup_config_set_bool(KEY_ON, cJSON_IsTrue(on));
    cJSON * pause = cJSON_GetObjectItem(p, "pauseOnFail");
    if (cJSON_IsBool(pause)) lottup_config_set_bool(KEY_PAUSE, cJSON_IsTrue(pause));
    po.last_total = 0;   // re-check on the next tick
    return true;
}
