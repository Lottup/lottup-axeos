#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "psa/crypto.h"
#include "freertos/task.h"

#include "autotune_task.h"
#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_update.h"
#include "nvs_config.h"
#include <time.h>

static const char * TAG = "lottup_update";

#define RELEASE_URL     "https://api.github.com/repos/" LOTTUP_UPDATE_REPO "/releases/latest"
#define USER_AGENT      "Lottup-AxeOS"
#define MAX_JSON        (96 * 1024)
#define FIRMWARE_ASSET  "esp-miner.bin"
#define SHA_ASSET       "esp-miner.bin.sha256"

typedef enum { ST_IDLE = 0, ST_DOWNLOADING, ST_VERIFYING, ST_DONE, ST_ERROR } update_state_t;

static struct {
    char latest[32];
    char bin_url[256];
    char sha_url[256];
    bool known;               // the last check found a release with firmware and checksum
    update_state_t state;
    int progress;
    char message[96];
    TaskHandle_t task;
} up;

// ---------------------------------------------------------------------------
// Versions look like v2.15.4-lottup.3, development builds add -N-gHASH-dirty.
// ---------------------------------------------------------------------------

typedef struct { int major, minor, patch, lottup; bool dev; } version_t;

static bool parse_version(const char * text, version_t * v)
{
    memset(v, 0, sizeof(*v));
    int used = 0;
    if (sscanf(text, "v%d.%d.%d-lottup.%d%n", &v->major, &v->minor, &v->patch, &v->lottup, &used) < 4) return false;
    v->dev = text[used] != '\0';
    return true;
}

static int compare_versions(const version_t * a, const version_t * b)
{
    if (a->major != b->major) return a->major - b->major;
    if (a->minor != b->minor) return a->minor - b->minor;
    if (a->patch != b->patch) return a->patch - b->patch;
    return a->lottup - b->lottup;
}

// The NerdOctaxe is only supported since this version. Anything older leaves it
// without mining.
#define NERDOCTAXE_BOARD "nerdoctaxe-3.1"
static const version_t NERDOCTAXE_SINCE = { .major = 2, .minor = 15, .patch = 4, .lottup = 6 };

static bool is_nerdoctaxe(void)
{
    char * board = nvs_config_get_string(NVS_CONFIG_BOARD_VERSION);
    bool match = board && strcmp(board, NERDOCTAXE_BOARD) == 0;
    free(board);
    return match;
}

// ---------------------------------------------------------------------------
// Small HTTPS GET into a PSRAM buffer
// ---------------------------------------------------------------------------

static char * https_get(const char * url, int max, int * status_out)
{
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = USER_AGENT,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .max_redirection_count = 5,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return NULL;
    esp_http_client_set_header(client, "Accept", "application/vnd.github+json");

    char * buf = NULL;
    bool opened = false;
    // Release downloads redirect to GitHub's file servers; open/read doesn't
    // follow redirects by itself (only perform() does), so do it here.
    for (int hop = 0; hop < 5; hop++) {
        if (esp_http_client_open(client, 0) != ESP_OK) break;
        esp_http_client_fetch_headers(client);
        *status_out = esp_http_client_get_status_code(client);
        if (*status_out >= 300 && *status_out < 400 && esp_http_client_set_redirection(client) == ESP_OK) {
            esp_http_client_close(client);
            continue;
        }
        opened = true;
        break;
    }
    if (opened) {
        buf = heap_caps_malloc(max + 1, MALLOC_CAP_SPIRAM);
        int len = 0;
        while (buf && len < max) {
            int r = esp_http_client_read(client, buf + len, max - len);
            if (r <= 0) break;
            len += r;
        }
        if (buf) buf[len] = '\0';
    }
    esp_http_client_cleanup(client);
    return buf;
}

// ---------------------------------------------------------------------------
// Check
// ---------------------------------------------------------------------------

static cJSON * do_check(void)
{
    cJSON * out = cJSON_CreateObject();
    if (!out) return NULL;

    const char * current = esp_app_get_description()->version;
    cJSON_AddStringToObject(out, "current", current);

    int status = 0;
    char * body = https_get(RELEASE_URL, MAX_JSON, &status);
    if (!body || status != 200) {
        cJSON_AddStringToObject(out, "error", status ? "GitHub answered with an error, try again later" : "Could not reach GitHub");
        free(body);
        return out;
    }

    cJSON * rel = cJSON_Parse(body);
    free(body);
    cJSON * tag = rel ? cJSON_GetObjectItem(rel, "tag_name") : NULL;
    if (!cJSON_IsString(tag)) {
        cJSON_AddStringToObject(out, "error", "Unexpected answer from GitHub");
        cJSON_Delete(rel);
        return out;
    }

    char bin_url[256] = "", sha_url[256] = "";
    cJSON * assets = cJSON_GetObjectItem(rel, "assets");
    cJSON * asset;
    cJSON_ArrayForEach(asset, assets) {
        cJSON * name = cJSON_GetObjectItem(asset, "name");
        cJSON * url = cJSON_GetObjectItem(asset, "browser_download_url");
        if (!cJSON_IsString(name) || !cJSON_IsString(url)) continue;
        if (strcmp(name->valuestring, FIRMWARE_ASSET) == 0) strlcpy(bin_url, url->valuestring, sizeof(bin_url));
        if (strcmp(name->valuestring, SHA_ASSET) == 0) strlcpy(sha_url, url->valuestring, sizeof(sha_url));
    }

    version_t cur, lat;
    bool cur_ok = parse_version(current, &cur);
    bool lat_ok = parse_version(tag->valuestring, &lat);
    bool newer = lat_ok && (!cur_ok || compare_versions(&lat, &cur) > 0);

    if (is_nerdoctaxe() && (!lat_ok || compare_versions(&lat, &NERDOCTAXE_SINCE) < 0)) {
        newer = false;
        bin_url[0] = '\0'; // not installable
    }

    cJSON_AddStringToObject(out, "latest", tag->valuestring);
    cJSON_AddBoolToObject(out, "newer", newer && bin_url[0] && sha_url[0]);
    cJSON_AddBoolToObject(out, "installable", bin_url[0] && sha_url[0]);
    cJSON_AddBoolToObject(out, "devBuild", cur_ok && cur.dev);
    cJSON * published = cJSON_GetObjectItem(rel, "published_at");
    if (cJSON_IsString(published)) cJSON_AddStringToObject(out, "publishedAt", published->valuestring);
    cJSON * html = cJSON_GetObjectItem(rel, "html_url");
    if (cJSON_IsString(html)) cJSON_AddStringToObject(out, "notesUrl", html->valuestring);
    if (newer && (!bin_url[0] || !sha_url[0])) {
        cJSON_AddStringToObject(out, "error", "The latest release is missing its firmware or checksum file");
    }

    if (up.state != ST_DOWNLOADING && up.state != ST_VERIFYING) {
        up.known = bin_url[0] && sha_url[0];
        strlcpy(up.latest, tag->valuestring, sizeof(up.latest));
        strlcpy(up.bin_url, bin_url, sizeof(up.bin_url));
        strlcpy(up.sha_url, sha_url, sizeof(up.sha_url));
    }

    cJSON_Delete(rel);
    return out;
}

// The TLS handshake needs more stack than the web server's handler task has
// to spare, so the check runs in a short-lived task of its own.
typedef struct {
    SemaphoreHandle_t done;
    cJSON * result;
} check_job_t;

static void check_task(void * arg)
{
    check_job_t * job = arg;
    job->result = do_check();
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

cJSON * lottup_update_check(void)
{
    check_job_t * job = calloc(1, sizeof(*job));
    if (!job) return NULL;
    job->done = xSemaphoreCreateBinary();
    if (!job->done || xTaskCreate(check_task, "lottup check", 8192, job, 3, NULL) != pdPASS) {
        if (job->done) vSemaphoreDelete(job->done);
        free(job);
        cJSON * out = cJSON_CreateObject();
        if (out) cJSON_AddStringToObject(out, "error", "Not enough memory to check right now");
        return out;
    }
    if (xSemaphoreTake(job->done, pdMS_TO_TICKS(40000)) != pdTRUE) {
        // Leave the job to the task; it will finish on its own.
        cJSON * out = cJSON_CreateObject();
        if (out) cJSON_AddStringToObject(out, "error", "GitHub took too long to answer");
        return out;
    }
    cJSON * result = job->result;
    vSemaphoreDelete(job->done);
    free(job);
    return result;
}

// ---------------------------------------------------------------------------
// Install
// ---------------------------------------------------------------------------

// SHA-256 of the first `len` bytes of a partition, the same as sha256sum of the
// downloaded file. (esp_partition_get_sha256 returns the image's own embedded
// digest instead, which doesn't match the published checksum.)
static bool partition_sha256(const esp_partition_t * part, size_t len, char out_hex[65])
{
    uint8_t * buf = heap_caps_malloc(4096, MALLOC_CAP_DEFAULT);
    if (!buf) return false;
    psa_crypto_init();
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    bool ok = psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS;
    for (size_t off = 0; ok && off < len; off += 4096) {
        size_t n = len - off < 4096 ? len - off : 4096;
        ok = esp_partition_read(part, off, buf, n) == ESP_OK && psa_hash_update(&op, buf, n) == PSA_SUCCESS;
    }
    uint8_t digest[32];
    size_t digest_len = 0;
    ok = ok && psa_hash_finish(&op, digest, sizeof(digest), &digest_len) == PSA_SUCCESS;
    if (!ok) psa_hash_abort(&op);
    free(buf);
    if (!ok) return false;
    for (int i = 0; i < 32; i++) sprintf(out_hex + i * 2, "%02x", digest[i]);
    out_hex[64] = 0;
    return true;
}

// Whether the first `len` bytes of a partition contain `text`
static bool partition_contains(const esp_partition_t * part, size_t len, const char * text)
{
    size_t text_len = strlen(text), kept = 0;
    char * buf = heap_caps_malloc(4096, MALLOC_CAP_DEFAULT);
    if (!buf) return false;
    bool found = false;
    for (size_t off = 0; !found && off < len;) {
        size_t n = 4096 - kept;
        if (n > len - off) n = len - off;
        if (esp_partition_read(part, off, buf + kept, n) != ESP_OK) break;
        off += n;
        n += kept;
        found = memmem(buf, n, text, text_len) != NULL;
        kept = n < text_len ? n : text_len - 1; // it may continue in the next block
        memmove(buf, buf + n - kept, kept);
    }
    free(buf);
    return found;
}

static void fail(const char * msg)
{
    up.state = ST_ERROR;
    strlcpy(up.message, msg, sizeof(up.message));
    ESP_LOGE(TAG, "%s", msg);
}

static void install_task(void * arg)
{
    // 1. Expected checksum
    int status = 0;
    char * sha_text = https_get(up.sha_url, 512, &status);
    char expected[65] = "";
    if (sha_text && status == 200) sscanf(sha_text, "%64s", expected);
    free(sha_text);
    if (strlen(expected) != 64) {
        fail("Could not download the checksum file");
        goto done;
    }

    // 2. Download into the other OTA partition
    esp_http_client_config_t http = {
        .url = up.bin_url,
        .timeout_ms = 20000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = USER_AGENT,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .max_redirection_count = 5,
        .keep_alive_enable = true,
    };
    esp_https_ota_config_t ota = { .http_config = &http };
    esp_https_ota_handle_t handle = NULL;
    if (esp_https_ota_begin(&ota, &handle) != ESP_OK) {
        fail("Could not start the download");
        goto done;
    }

    int total = esp_https_ota_get_image_size(handle);
    esp_err_t err;
    while ((err = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int read = esp_https_ota_get_image_len_read(handle);
        if (total > 0) up.progress = read * 100 / total;
    }
    if (err != ESP_OK || !esp_https_ota_is_complete_data_received(handle)) {
        esp_https_ota_abort(handle);
        fail("The download was interrupted");
        goto done;
    }

    // 3. Check it against the published checksum before it can boot
    up.state = ST_VERIFYING;
    up.progress = 100;
    strlcpy(up.message, "Checking the download", sizeof(up.message));
    const esp_partition_t * target = esp_ota_get_next_update_partition(NULL);
    int downloaded = esp_https_ota_get_image_len_read(handle);
    char actual[65];
    if (!target || downloaded <= 0 || !partition_sha256(target, downloaded, actual)) {
        esp_https_ota_abort(handle);
        fail("Could not check the download");
        goto done;
    }
    if (strcasecmp(actual, expected) != 0) {
        esp_https_ota_abort(handle);
        fail("The download doesn't match its checksum, nothing was changed");
        goto done;
    }

    if (is_nerdoctaxe() && !partition_contains(target, downloaded, NERDOCTAXE_BOARD)) {
        esp_https_ota_abort(handle);
        fail("This version doesn't support the NerdOctaxe. Keeping the current one.");
        goto done;
    }

    if (esp_https_ota_finish(handle) != ESP_OK) {
        fail("The new firmware didn't pass validation");
        goto done;
    }

    up.state = ST_DONE;
    snprintf(up.message, sizeof(up.message), "Installed %s, restarting", up.latest);
    ESP_LOGI(TAG, "%s", up.message);
    vTaskDelay(pdMS_TO_TICKS(3000));
    esp_restart();

done:
    up.task = NULL;
    vTaskDelete(NULL);
}

bool lottup_update_install(void)
{
    if (!up.known || up.task || up.state == ST_DOWNLOADING || up.state == ST_VERIFYING) return false;
    up.state = ST_DOWNLOADING;
    up.progress = 0;
    snprintf(up.message, sizeof(up.message), "Downloading %s", up.latest);
    // Internal RAM stack: this task writes to flash.
    if (xTaskCreate(install_task, "lottup update", 8192, NULL, 3, &up.task) != pdPASS) {
        fail("Not enough memory to start the update");
        return false;
    }
    return true;
}

cJSON * lottup_update_status(void)
{
    static const char * names[] = { "idle", "downloading", "verifying", "done", "error" };
    cJSON * out = cJSON_CreateObject();
    if (!out) return NULL;
    cJSON_AddStringToObject(out, "state", names[up.state]);
    cJSON_AddNumberToObject(out, "progress", up.progress);
    cJSON_AddStringToObject(out, "message", up.message);
    return out;
}

// ---------------------------------------------------------------------------
// Automatic updates
// ---------------------------------------------------------------------------

#define KEY_AUTO_CHECK   "au_chk"
#define KEY_AUTO_INSTALL "au_inst"
#define KEY_INSTALL_TIME "au_time"    // minutes after midnight
#define KEY_CHECK_DAY    "au_day"     // year * 1000 + day of year of the last check
#define KEY_SEEN         "au_seen"    // newest version already announced
#define DEFAULT_INSTALL_TIME (4 * 60)
#define INSTALL_WINDOW_MIN   120

static char pending[32];   // a newer release waiting for the install window

static int today_code(const struct tm * local)
{
    return (local->tm_year % 100) * 1000 + local->tm_yday;
}

void lottup_update_daily(void)
{
    if (!lottup_config_get_bool(KEY_AUTO_CHECK, true)) return;
    time_t now = time(NULL);
    if (now < 1600000000) return;
    struct tm local;
    localtime_r(&now, &local);
    int minute = local.tm_hour * 60 + local.tm_min;
    bool auto_install = lottup_config_get_bool(KEY_AUTO_INSTALL, false);
    int at = lottup_config_get_u16(KEY_INSTALL_TIME, DEFAULT_INSTALL_TIME);
    int since = (minute - at + 1440) % 1440;
    bool in_window = since < INSTALL_WINDOW_MIN;

    // Once a day, and again at the start of the install window
    if (lottup_config_get_u16(KEY_CHECK_DAY, 0) != today_code(&local) || (auto_install && in_window && !pending[0])) {
        lottup_config_set_u16(KEY_CHECK_DAY, today_code(&local));
        cJSON * r = do_check();
        cJSON * newer = r ? cJSON_GetObjectItem(r, "newer") : NULL;
        cJSON * latest = r ? cJSON_GetObjectItem(r, "latest") : NULL;
        if (cJSON_IsTrue(newer) && cJSON_IsString(latest)) {
            strlcpy(pending, latest->valuestring, sizeof(pending));
            char seen[32];
            lottup_config_get_str(KEY_SEEN, seen, sizeof(seen), "");
            if (strcmp(seen, pending) != 0) {
                lottup_config_set_str(KEY_SEEN, pending);
                char msg[200];
                if (auto_install) {
                    snprintf(msg, sizeof(msg), "Lottup AxeOS %s is out. It will install itself tonight at %02d:%02d.", pending, at / 60, at % 60);
                } else {
                    snprintf(msg, sizeof(msg), "Lottup AxeOS %s is out. Open Update > Check for updates on your miner to install it.", pending);
                }
                lottup_alerts_send(LOTTUP_ALERT_INFO, "Update available", msg);
            }
        } else if (r && !cJSON_GetObjectItem(r, "error")) {
            pending[0] = '\0';
        }
        cJSON_Delete(r);
    }

    if (auto_install && in_window && pending[0] && !AUTOTUNE_is_running() && up.known && strcmp(up.latest, pending) == 0) {
        ESP_LOGI(TAG, "Installing %s automatically", pending);
        char msg[120];
        snprintf(msg, sizeof(msg), "Installing Lottup AxeOS %s now. The miner restarts when it's done.", pending);
        lottup_alerts_send(LOTTUP_ALERT_INFO, "Updating", msg);
        vTaskDelay(pdMS_TO_TICKS(3000));   // let the alert go out first
        if (lottup_update_install()) pending[0] = '\0';
    }
}

void lottup_update_settings_json(cJSON * root)
{
    cJSON * s = cJSON_AddObjectToObject(root, "updates");
    cJSON_AddBoolToObject(s, "autoCheck", lottup_config_get_bool(KEY_AUTO_CHECK, true));
    cJSON_AddBoolToObject(s, "autoInstall", lottup_config_get_bool(KEY_AUTO_INSTALL, false));
    cJSON_AddNumberToObject(s, "installTime", lottup_config_get_u16(KEY_INSTALL_TIME, DEFAULT_INSTALL_TIME));
    if (pending[0]) cJSON_AddStringToObject(s, "pending", pending);
}

bool lottup_update_apply_json(cJSON * root)
{
    cJSON * s = cJSON_GetObjectItem(root, "updates");
    if (!cJSON_IsObject(s)) return true;
    cJSON * t = cJSON_GetObjectItem(s, "installTime");
    if (cJSON_IsNumber(t) && (t->valueint < 0 || t->valueint >= 1440)) return false;
    if (cJSON_IsNumber(t)) lottup_config_set_u16(KEY_INSTALL_TIME, t->valueint);
    cJSON * v;
    if (cJSON_IsBool(v = cJSON_GetObjectItem(s, "autoCheck"))) lottup_config_set_bool(KEY_AUTO_CHECK, cJSON_IsTrue(v));
    if (cJSON_IsBool(v = cJSON_GetObjectItem(s, "autoInstall"))) lottup_config_set_bool(KEY_AUTO_INSTALL, cJSON_IsTrue(v));
    return true;
}
