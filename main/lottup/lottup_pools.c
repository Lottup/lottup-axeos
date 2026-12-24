#include <errno.h>
#include <fcntl.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

#include "global_state.h"
#include "lottup_config.h"
#include "lottup_pools.h"

static const char * TAG = "lottup_pools";

#define CONNECT_TIMEOUT_MS 2500
#define ANSWER_TIMEOUT_MS  3000
#define TRIES              3       // the best one counts, so a hiccup does not
#define DEFAULT_PORT       3333
#define KEY_OWN            "pool_own"    // "host:port" of a mining server at home

typedef struct {
    char host[64];
    uint16_t port;
    const char * fee;      // NULL if unknown
    bool solo;
    bool configured;
    bool own;              // the server at home
    bool plain;            // Stratum V1 without TLS: we can ask it something
} target_t;

// Public Bitcoin solo pools that take a small miner without an account. The fee
// is what each pool's own work kept back from the finder on 2026-12-25.
// Pools that share the reward (like Parasite) don't belong here.
static const struct { const char * host; uint16_t port; const char * fee; } KNOWN[] = {
    { "stratum.ckpool.org",                  3333, "2%" },   // picks a region by itself
    { "frsolo.ckpool.org",                   3333, "2%" },
    { "desolo.ckpool.org",                   3333, "2%" },
    { "uesolo.ckpool.org",                   3333, "2%" },
    { "uwsolo.ckpool.org",                   3333, "2%" },
    { "sgsolo.ckpool.org",                   3333, "2%" },
    { "ausolo.ckpool.org",                   3333, "2%" },
    { "public-pool.io",                      3333, "0%" },
    { "solo.stratum.braiins.com",            3333, "0.5%" },
    { "solo.atlaspool.io",                   3333, "1.5%" },
    { "eu3.solopool.org",                    8005, "2%" },
    { "us1.solopool.org",                    8005, "2%" },
    { "stratum.sololuck.io",                 3333, "0%" },
    { "stratum.bitaxe.de",                   3333, "0%" },
    { "blitzpool.yourdevice.ch",             3333, "0%" },
    { "pool.solomining.de",                  3333, "0%" },
    { "pool.nerdminer.de",                   3333, "0%" },
    { "pool.nerdminer.io",                   3333, "0%" },
    { "stratum.findmyblock.xyz",             3335, "0%" },
    { "pool.noderunners.network",            1337, "0%" },
    { "pool.satoshiradio.nl",                3333, "0%" },
    { "solo.mineshop.eu",                    3333, "0%" },
    { "btc.solominelab.com",                 3333, "0.2%" },
    { "solo.solohash.co.uk",                 3333, "0.5%" },
    { "btc.eu.stratum.solo.powerpool.io",    3333, "1%" },
    { "btc.solofury.com",                    3333, "1%" },
};
#define KNOWN_COUNT (sizeof(KNOWN) / sizeof(KNOWN[0]))
#define MAX_TARGETS (1 + KNOWN_COUNT + MAX_POOLS)

static GlobalState * GLOBAL_STATE;

void lottup_pools_init(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
}

// Returns the time to connect, or -1. The caller closes *out_sock.
static int connect_ms(const char * host, uint16_t port, int * out_sock, char * err, size_t err_len)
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
    if (ms < 0) close(sock);
    else *out_sock = sock;
    return ms;
}

// Asks for a Stratum session and times the first reply. Some pools sit behind a
// relay network: connecting only reaches the nearest relay, the answer comes
// from the pool itself. No user is sent and nothing is mined.
static int answer_ms(int sock, char * err, size_t err_len)
{
    static const char HELLO[] = "{\"id\":1,\"method\":\"mining.subscribe\",\"params\":[\"lottup-axeos\"]}\n";
    char buf[512];

    int64_t start = esp_timer_get_time();
    if (send(sock, HELLO, sizeof(HELLO) - 1, 0) != sizeof(HELLO) - 1) {
        snprintf(err, err_len, "no answer");
        return -1;
    }
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(sock, &rfds);
    struct timeval tv = { .tv_sec = ANSWER_TIMEOUT_MS / 1000, .tv_usec = (ANSWER_TIMEOUT_MS % 1000) * 1000 };
    if (select(sock + 1, &rfds, NULL, NULL, &tv) <= 0) {
        snprintf(err, err_len, "no answer");
        return -1;
    }
    int ms = (int) ((esp_timer_get_time() - start) / 1000);
    int got = recv(sock, buf, sizeof(buf) - 1, 0);
    buf[got > 0 ? got : 0] = '\0';
    if (!strstr(buf, "\"result\"") && !strstr(buf, "\"mining.")) {
        snprintf(err, err_len, "not a mining server");   // for example a Bitcoin node's own port
        return -1;
    }
    return ms;
}

// "host" or "host:port". Returns false if it can't be a server address.
static bool parse_server(const char * text, char * host, size_t host_len, uint16_t * port)
{
    const char * colon = strchr(text, ':');
    size_t n = colon ? (size_t) (colon - text) : strlen(text);
    if (n == 0 || n >= host_len) return false;
    for (size_t i = 0; i < n; i++) {
        if (!isalnum((unsigned char) text[i]) && text[i] != '.' && text[i] != '-') return false;
    }
    long p = DEFAULT_PORT;
    if (colon) {
        char * end;
        p = strtol(colon + 1, &end, 10);
        if (end == colon + 1 || *end || p < 1 || p > 65535) return false;
    }
    memcpy(host, text, n);
    host[n] = '\0';
    *port = (uint16_t) p;
    return true;
}

static target_t * add_target(target_t * t, int * n, const char * host, uint16_t port)
{
    for (int i = 0; i < *n; i++) {
        if (strcasecmp(t[i].host, host) == 0 && t[i].port == port) return &t[i];
    }
    target_t * new = &t[(*n)++];
    strlcpy(new->host, host, sizeof(new->host));
    new->port = port;
    new->plain = true;
    return new;
}

static bool is_solo_host(const char * host)
{
    for (size_t i = 0; i < KNOWN_COUNT; i++) {
        if (strcasecmp(KNOWN[i].host, host) == 0) return true;
    }
    return strstr(host, "solo") || strstr(host, "public-pool");
}

// The server at home, the known pools and the ones in the Pool settings.
// Caller frees the list.
static target_t * build_targets(int * count)
{
    target_t * t = calloc(MAX_TARGETS, sizeof(target_t));
    *count = 0;
    if (!t) return NULL;

    char own[80], host[64];
    uint16_t port;
    if (lottup_config_get_str(KEY_OWN, own, sizeof(own), "") && parse_server(own, host, sizeof(host), &port)) {
        target_t * o = add_target(t, count, host, port);
        o->own = true;
        o->solo = true;
    }
    for (size_t i = 0; i < KNOWN_COUNT; i++) {
        target_t * k = add_target(t, count, KNOWN[i].host, KNOWN[i].port);
        k->fee = KNOWN[i].fee;
        k->solo = true;
    }
    for (int i = 0; i < MAX_POOLS; i++) {
        const PoolConfig * pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[i];
        if (!pool->url || !pool->url[0]) continue;
        target_t * c = add_target(t, count, pool->url, pool->port);
        c->configured = true;
        if (is_solo_host(pool->url)) c->solo = true;
        if (!c->own && !c->fee) c->plain = pool->tls == 0 && pool->protocol == STRATUM_PROTOCOL_V1;
    }
    return t;
}

static cJSON * target_json(const target_t * t)
{
    cJSON * o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "host", t->host);
    cJSON_AddNumberToObject(o, "port", t->port);
    if (t->fee) cJSON_AddStringToObject(o, "fee", t->fee);
    cJSON_AddBoolToObject(o, "solo", t->solo);
    cJSON_AddBoolToObject(o, "configured", t->configured);
    cJSON_AddBoolToObject(o, "own", t->own);
    return o;
}

cJSON * lottup_pools_list(void)
{
    int n;
    target_t * t = build_targets(&n);
    if (!t) return NULL;
    cJSON * out = cJSON_CreateObject();
    cJSON * arr = cJSON_AddArrayToObject(out, "pools");
    for (int i = 0; i < n; i++) cJSON_AddItemToArray(arr, target_json(&t[i]));
    free(t);
    return out;
}

typedef struct {
    SemaphoreHandle_t done;
    target_t target;
    cJSON * result;
} job_t;

static void test_task(void * arg)
{
    job_t * job = arg;
    const target_t * t = &job->target;
    char error[32] = "";
    int connect = -1, answer = -1;

    for (int i = 0; i < TRIES; i++) {
        char err[32] = "";
        int sock = -1, a = -1;
        int c = connect_ms(t->host, t->port, &sock, err, sizeof(err));
        if (c >= 0) {
            if (t->plain) a = answer_ms(sock, err, sizeof(err));
            close(sock);
            if (connect < 0 || c < connect) connect = c;
        }
        if (a >= 0 && (answer < 0 || a < answer)) answer = a;
        if (err[0]) {
            // Failing the first time is the result; later, the earlier times stand
            if (i == 0) strlcpy(error, err, sizeof(error));
            break;
        }
    }
    ESP_LOGI(TAG, "%s:%u -> connected in %d ms, answered in %d ms %s", t->host, t->port, connect, answer, error);

    cJSON * o = target_json(t);
    if (connect >= 0) cJSON_AddNumberToObject(o, "connectMs", connect);
    if (answer >= 0) cJSON_AddNumberToObject(o, "ms", answer);
    if (error[0]) cJSON_AddStringToObject(o, "error", error);
    job->result = o;
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

cJSON * lottup_pools_test(const char * host, uint16_t port, bool * known)
{
    int n;
    target_t * t = build_targets(&n);
    *known = true;
    if (!t) return NULL;
    int i = 0;
    while (i < n && (strcasecmp(t[i].host, host) != 0 || t[i].port != port)) i++;
    *known = i < n;
    job_t * job = *known ? calloc(1, sizeof(*job)) : NULL;
    if (job) job->target = t[i];
    free(t);
    if (!job) return NULL;

    job->done = xSemaphoreCreateBinary();
    // Internal stack: DNS and sockets are fine in PSRAM, but keep it simple and safe.
    if (!job->done || xTaskCreate(test_task, "lottup pools", 4096, job, 3, NULL) != pdPASS) {
        if (job->done) vSemaphoreDelete(job->done);
        free(job);
        return NULL;
    }
    // Every step in the task has its own time limit
    xSemaphoreTake(job->done, portMAX_DELAY);
    cJSON * result = job->result;
    vSemaphoreDelete(job->done);
    free(job);
    return result;
}

void lottup_pools_settings_json(cJSON * root)
{
    char own[80];
    lottup_config_get_str(KEY_OWN, own, sizeof(own), "");
    cJSON_AddStringToObject(cJSON_AddObjectToObject(root, "poolAdvisor"), "ownServer", own);
}

bool lottup_pools_apply_json(cJSON * root)
{
    cJSON * own = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "poolAdvisor"), "ownServer");
    if (!cJSON_IsString(own)) return true;
    char host[64], text[80] = "";
    uint16_t port;
    if (own->valuestring[0]) {
        if (!parse_server(own->valuestring, host, sizeof(host), &port)) return false;
        snprintf(text, sizeof(text), "%s:%u", host, port);
    }
    lottup_config_set_str(KEY_OWN, text);
    return true;
}
