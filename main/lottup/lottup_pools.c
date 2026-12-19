#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

#include "global_state.h"
#include "lottup_pools.h"

static const char * TAG = "lottup_pools";

#define CONNECT_TIMEOUT_MS 2500
#define MAX_TARGETS        12

typedef struct {
    char host[64];
    uint16_t port;
    const char * fee;      // as published by the pool, NULL if unknown
    bool solo;
    bool configured;
    int ms;                // -1 if it failed
    char error[32];
} target_t;

// Well-known solo pools. Fees as published by each pool.
static const struct { const char * host; uint16_t port; const char * fee; } KNOWN[] = {
    { "public-pool.io",    3333, "0%" },
    { "solo.ckpool.org",   3333, "2%" },
    { "eusolo.ckpool.org", 3333, "2%" },
    { "ussolo.ckpool.org", 3333, "2%" },
};

static GlobalState * GLOBAL_STATE;

void lottup_pools_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

static int connect_ms(const char * host, uint16_t port, char * err, size_t err_len)
{
    char port_str[8];
    snprintf(port_str, sizeof(port_str), "%u", port);
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM };
    struct addrinfo * res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        snprintf(err, err_len, "name not found");
        return -1;
    }

    int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock < 0) {
        freeaddrinfo(res);
        snprintf(err, err_len, "no socket");
        return -1;
    }
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);

    int64_t start = esp_timer_get_time();
    int rc = connect(sock, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    int ms = -1;

    if (rc == 0) {
        ms = (int) ((esp_timer_get_time() - start) / 1000);
    } else if (errno == EINPROGRESS) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(sock, &wfds);
        struct timeval tv = { .tv_sec = CONNECT_TIMEOUT_MS / 1000, .tv_usec = (CONNECT_TIMEOUT_MS % 1000) * 1000 };
        if (select(sock + 1, NULL, &wfds, NULL, &tv) > 0) {
            int so_error = 0;
            socklen_t len = sizeof(so_error);
            getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_error, &len);
            if (so_error == 0) ms = (int) ((esp_timer_get_time() - start) / 1000);
            else snprintf(err, err_len, "refused");
        } else {
            snprintf(err, err_len, "timed out");
        }
    } else {
        snprintf(err, err_len, "unreachable");
    }
    close(sock);
    return ms;
}

static int add_target(target_t * t, int n, const char * host, uint16_t port, const char * fee, bool solo, bool configured)
{
    if (!host || !host[0] || n >= MAX_TARGETS) return n;
    for (int i = 0; i < n; i++) {
        if (strcasecmp(t[i].host, host) == 0 && t[i].port == port) {
            if (configured) t[i].configured = true;
            return n;
        }
    }
    memset(&t[n], 0, sizeof(t[n]));
    strlcpy(t[n].host, host, sizeof(t[n].host));
    t[n].port = port;
    t[n].fee = fee;
    t[n].solo = solo;
    t[n].configured = configured;
    return n + 1;
}

typedef struct {
    SemaphoreHandle_t done;
    cJSON * result;
} job_t;

static void test_task(void * arg)
{
    job_t * job = arg;
    target_t * t = calloc(MAX_TARGETS, sizeof(target_t));
    cJSON * out = cJSON_CreateObject();
    if (!t || !out) goto done;

    int n = 0;
    for (size_t i = 0; i < sizeof(KNOWN) / sizeof(KNOWN[0]); i++) {
        n = add_target(t, n, KNOWN[i].host, KNOWN[i].port, KNOWN[i].fee, true, false);
    }
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    for (int i = 0; i < MAX_POOLS; i++) {
        const char * url = sys->pools[i].url;
        if (!url || !url[0]) continue;
        bool solo = strstr(url, "solo") || strstr(url, "public-pool");
        n = add_target(t, n, url, sys->pools[i].port, NULL, solo, true);
    }

    cJSON * arr = cJSON_AddArrayToObject(out, "pools");
    for (int i = 0; i < n; i++) {
        t[i].ms = connect_ms(t[i].host, t[i].port, t[i].error, sizeof(t[i].error));
        ESP_LOGI(TAG, "%s:%u -> %d ms %s", t[i].host, t[i].port, t[i].ms, t[i].error);
        cJSON * o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "host", t[i].host);
        cJSON_AddNumberToObject(o, "port", t[i].port);
        if (t[i].fee) cJSON_AddStringToObject(o, "fee", t[i].fee);
        cJSON_AddBoolToObject(o, "solo", t[i].solo);
        cJSON_AddBoolToObject(o, "configured", t[i].configured);
        if (t[i].ms >= 0) cJSON_AddNumberToObject(o, "ms", t[i].ms);
        else cJSON_AddStringToObject(o, "error", t[i].error);
        cJSON_AddItemToArray(arr, o);
    }

done:
    free(t);
    job->result = out;
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

cJSON * lottup_pools_test(void)
{
    job_t * job = calloc(1, sizeof(*job));
    if (!job) return NULL;
    job->done = xSemaphoreCreateBinary();
    // Internal stack: DNS and sockets are fine in PSRAM, but keep it simple and safe.
    if (!job->done || xTaskCreate(test_task, "lottup pools", 4096, job, 3, NULL) != pdPASS) {
        if (job->done) vSemaphoreDelete(job->done);
        free(job);
        return NULL;
    }
    if (xSemaphoreTake(job->done, pdMS_TO_TICKS(MAX_TARGETS * (CONNECT_TIMEOUT_MS + 1500))) != pdTRUE) {
        return NULL;   // the task still owns the job and finishes on its own
    }
    cJSON * result = job->result;
    vSemaphoreDelete(job->done);
    free(job);
    return result;
}
