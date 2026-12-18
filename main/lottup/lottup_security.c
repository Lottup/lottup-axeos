#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "psa/crypto.h"

#include "lottup_config.h"
#include "lottup_security.h"

static const char * TAG = "lottup_security";

#define KEY_HASH "pw_hash"
#define KEY_SALT "pw_salt"

static int64_t unlocked_until_us;
static int failed_attempts;
static int64_t blocked_until_us;

static void hash_password(const char * salt, const char * password, char out_hex[65])
{
    uint8_t digest[32] = {0};
    size_t digest_len = 0;
    psa_crypto_init();   // no-op if already initialised

    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS
        || psa_hash_update(&op, (const uint8_t *) salt, strlen(salt)) != PSA_SUCCESS
        || psa_hash_update(&op, (const uint8_t *) password, strlen(password)) != PSA_SUCCESS
        || psa_hash_finish(&op, digest, sizeof(digest), &digest_len) != PSA_SUCCESS) {
        psa_hash_abort(&op);
        ESP_LOGE(TAG, "SHA-256 failed");
    }
    for (int i = 0; i < 32; i++) sprintf(out_hex + i * 2, "%02x", digest[i]);
    out_hex[64] = 0;
}

bool lottup_security_has_password(void)
{
    char hash[65];
    return lottup_config_get_str(KEY_HASH, hash, sizeof(hash), NULL) && hash[0];
}

bool lottup_security_is_unlocked(void)
{
    return !lottup_security_has_password() || esp_timer_get_time() < unlocked_until_us;
}

uint32_t lottup_security_unlock_seconds_left(void)
{
    if (!lottup_security_has_password()) return 0;
    int64_t left = unlocked_until_us - esp_timer_get_time();
    return left > 0 ? (uint32_t) (left / 1000000) : 0;
}

bool lottup_security_unlock(const char * password)
{
    int64_t now = esp_timer_get_time();
    if (now < blocked_until_us) return false;   // slow down guessing

    char salt[33], stored[65], given[65];
    if (!lottup_config_get_str(KEY_HASH, stored, sizeof(stored), NULL) || !stored[0]) return true;
    lottup_config_get_str(KEY_SALT, salt, sizeof(salt), "");
    hash_password(salt, password ? password : "", given);

    if (strcmp(stored, given) == 0) {
        failed_attempts = 0;
        unlocked_until_us = now + (int64_t) LOTTUP_UNLOCK_WINDOW_S * 1000000;
        ESP_LOGI(TAG, "Unlocked for %d s", LOTTUP_UNLOCK_WINDOW_S);
        return true;
    }

    failed_attempts++;
    if (failed_attempts >= 5) {
        blocked_until_us = now + 60LL * 1000000;
        failed_attempts = 0;
        ESP_LOGW(TAG, "Too many wrong passwords, blocking unlock for 60 s");
    }
    return false;
}

void lottup_security_lock(void)
{
    unlocked_until_us = 0;
}

void lottup_security_physical_unlock(void)
{
    unlocked_until_us = esp_timer_get_time() + (int64_t) LOTTUP_UNLOCK_WINDOW_S * 1000000;
    ESP_LOGW(TAG, "Unlocked by BOOT button for %d s", LOTTUP_UNLOCK_WINDOW_S);
}

void lottup_security_set_password(const char * password)
{
    if (!password || !password[0]) {
        lottup_config_set_str(KEY_HASH, "");
        unlocked_until_us = 0;
        ESP_LOGI(TAG, "Password removed");
        return;
    }

    uint8_t raw[16];
    esp_fill_random(raw, sizeof(raw));
    char salt[33], hash[65];
    for (int i = 0; i < 16; i++) sprintf(salt + i * 2, "%02x", raw[i]);
    hash_password(salt, password, hash);

    lottup_config_set_str(KEY_SALT, salt);
    lottup_config_set_str(KEY_HASH, hash);
    // Keep the settings open for a while so the user can finish editing.
    unlocked_until_us = esp_timer_get_time() + (int64_t) LOTTUP_UNLOCK_WINDOW_S * 1000000;
    ESP_LOGI(TAG, "Password set");
}
