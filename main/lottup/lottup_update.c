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

#include "lottup_update.h"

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
