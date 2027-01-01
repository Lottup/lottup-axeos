#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "global_state.h"
#include "utils.h"

#include "lottup_alerts.h"
#include "lottup_candidates.h"
#include "lottup_config.h"

static const char * TAG = "lottup_candidates";

#define KEY_COUNT     "bc_n"        // how many were ever recorded
#define KEY_RECORD    "bc_%d"       // slot = number % LOTTUP_CANDIDATES_KEPT
#define ANSWER_WAIT_S 30
#define RECORD_LEN    700

typedef enum { ANSWER_NONE = 0, ANSWER_ACCEPTED, ANSWER_REJECTED } answer_t;

static GlobalState * GLOBAL_STATE;

// One at a time: written by the chip task and the pool task, saved by the monitor.
static struct {
    volatile bool waiting;       // found, not saved with its answer yet
    volatile bool saved;         // first copy is in flash
    int64_t found_us;
    time_t at;
    uint8_t header[80];
    uint8_t hash[32];
    double diff, network;
    char pool[64];
    char job[32];
    char extranonce2[24];
    int uid;
    bool sent;
    volatile answer_t answer;
    bool matched;                // the answer names this share
    float answer_ms;
    char reason[48];
    int slot;
} now_c;

void lottup_candidates_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

void lottup_candidates_header(const bm_job * job, uint32_t nonce, uint32_t rolled_version, uint8_t header[80])
{
    memcpy(header, &rolled_version, 4);
    reverse_32bit_words(job->prev_block_hash, header + 4);
    reverse_32bit_words(job->merkle_root, header + 36);
    memcpy(header + 68, &job->ntime, 4);
    memcpy(header + 72, &job->target, 4);
    memcpy(header + 76, &nonce, 4);
}

void lottup_candidates_check(const bm_job * job, uint32_t nonce, uint32_t rolled_version, double diff, int uid, bool sent)
{
    if (!GLOBAL_STATE) return;
    double network = networkDifficulty(job->target);
    if (diff < network) return;
    if (now_c.waiting) {
        ESP_LOGW(TAG, "A second candidate while the first is still open: not recorded");
        return;
    }
    memset(&now_c, 0, sizeof(now_c));
    now_c.found_us = esp_timer_get_time();
    now_c.at = time(NULL);
    lottup_candidates_header(job, nonce, rolled_version, now_c.header);
    double_sha256_bin(now_c.header, 80, now_c.hash);
    now_c.diff = diff;
    now_c.network = network;

    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    uint16_t active = sys->is_using_fallback ? sys->secondary_pool_index : sys->primary_pool_index;
    snprintf(now_c.pool, sizeof(now_c.pool), "%s:%u", sys->pools[active].url ? sys->pools[active].url : "?", sys->pools[active].port);
    strlcpy(now_c.job, job->jobid ? job->jobid : "", sizeof(now_c.job));
    strlcpy(now_c.extranonce2, job->extranonce2 ? job->extranonce2 : "", sizeof(now_c.extranonce2));
    now_c.uid = uid;
    now_c.sent = sent;
    now_c.waiting = true;
}

void lottup_candidates_answer(int uid, bool accepted, const char * reason)
{
    if (!now_c.waiting || now_c.answer != ANSWER_NONE || !now_c.sent) return;
    if (uid >= 0 && now_c.uid >= 0 && uid != now_c.uid) return;
    now_c.matched = uid >= 0 && now_c.uid >= 0;
    now_c.answer_ms = (esp_timer_get_time() - now_c.found_us) / 1000.0f;
    strlcpy(now_c.reason, reason ? reason : "", sizeof(now_c.reason));
    now_c.answer = accepted ? ANSWER_ACCEPTED : ANSWER_REJECTED;
}

static void save(void)
{
    char header[161], hash[65], key[16];
    uint8_t shown[32];
    bin2hex(now_c.header, 80, header, sizeof(header));
    for (int i = 0; i < 32; i++) shown[i] = now_c.hash[31 - i];   // the way block explorers print it
    bin2hex(shown, 32, hash, sizeof(hash));

    cJSON * json = cJSON_CreateObject();
    cJSON_AddNumberToObject(json, "time", (double) now_c.at);
    cJSON_AddStringToObject(json, "hash", hash);
    cJSON_AddStringToObject(json, "header", header);
    cJSON_AddNumberToObject(json, "difficulty", now_c.diff);
    cJSON_AddNumberToObject(json, "networkDifficulty", now_c.network);
    cJSON_AddStringToObject(json, "pool", now_c.pool);
    cJSON_AddStringToObject(json, "job", now_c.job);
    cJSON_AddStringToObject(json, "extranonce2", now_c.extranonce2);
    cJSON_AddNumberToObject(json, "sent", now_c.sent ? 1 : 0);
    cJSON_AddStringToObject(json, "answer", now_c.answer == ANSWER_ACCEPTED ? "accepted" : now_c.answer == ANSWER_REJECTED ? "rejected" : "none");
    cJSON_AddNumberToObject(json, "answerMatched", now_c.matched ? 1 : 0);
    cJSON_AddNumberToObject(json, "answerMs", now_c.answer_ms);
    cJSON_AddStringToObject(json, "reason", now_c.reason);
    char * text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!text) return;

    if (!now_c.saved) {
        uint16_t count = lottup_config_get_u16(KEY_COUNT, 0);
        now_c.slot = count % LOTTUP_CANDIDATES_KEPT;
        lottup_config_set_u16(KEY_COUNT, count + 1);
    }
    snprintf(key, sizeof(key), KEY_RECORD, now_c.slot);
    lottup_config_set_str(key, text);
    free(text);
    now_c.saved = true;
}

void lottup_candidates_tick(int64_t now_us)
{
    if (!now_c.waiting) return;
    if (!now_c.saved) save();   // right away, in case the power goes before the pool answers

    bool late = now_us - now_c.found_us > (int64_t) ANSWER_WAIT_S * 1000000;
    if (now_c.answer == ANSWER_NONE && now_c.sent && !late) return;
    save();

    char msg[256];
    if (!now_c.sent) {
        snprintf(msg, sizeof(msg), "A share met the network difficulty, but there was no pool connection to send it over (%s). The record is on the Lottery page.", now_c.pool);
    } else if (now_c.answer == ANSWER_ACCEPTED) {
        snprintf(msg, sizeof(msg), "The pool (%s) accepted the share that met the network difficulty, after %.0f ms. That is not a confirmed block yet: check the pool and your wallet. The record is on the Lottery page.",
                 now_c.pool, now_c.answer_ms);
    } else if (now_c.answer == ANSWER_REJECTED) {
        snprintf(msg, sizeof(msg), "The pool (%s) REJECTED the share that met the network difficulty: %s. The record is on the Lottery page.", now_c.pool,
                 now_c.reason[0] ? now_c.reason : "no reason given");
    } else {
        snprintf(msg, sizeof(msg), "The share that met the network difficulty was sent to %s, but the pool gave no answer within %d seconds. Check the pool. The record is on the Lottery page.",
                 now_c.pool, ANSWER_WAIT_S);
    }
    lottup_alerts_send(LOTTUP_ALERT_URGENT, "Block candidate: what the pool said", msg);
    ESP_LOGW(TAG, "%s", msg);
    now_c.waiting = false;
}

cJSON * lottup_candidates_json(void)
{
    cJSON * list = cJSON_CreateArray();
    uint16_t count = lottup_config_get_u16(KEY_COUNT, 0);
    char * text = malloc(RECORD_LEN);
    if (!text) return list;
    for (int i = 1; i <= LOTTUP_CANDIDATES_KEPT && i <= count; i++) {
        char key[16];
        snprintf(key, sizeof(key), KEY_RECORD, (count - i) % LOTTUP_CANDIDATES_KEPT);
        if (!lottup_config_get_str(key, text, RECORD_LEN, "")) continue;
        cJSON * item = cJSON_Parse(text);
        if (item) cJSON_AddItemToArray(list, item);
    }
    free(text);
    return list;
}
