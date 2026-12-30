#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include <time.h>

#include "http_server.h"
#include "nvs_config.h"
#include "global_state.h"
#include "autotune_task.h"
#include "lottup_update.h"
#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_api.h"
#include "lottup_history.h"
#include "lottup_schedule.h"
#include "lottup_security.h"
#include "lottup_watchdog.h"
#include "lottup_summary.h"
#include "lottup_quiet.h"
#include "lottup_payout.h"
#include "lottup_health.h"
#include "lottup_pools.h"
#include "lottup_peers.h"
#include "lottup_candidates.h"
#include "lottup_netwatch.h"
#include "lottup_events.h"
#include "lottup_achievements.h"
#include "lottup_screen.h"

static const char * TAG = "lottup_api";

#define MAX_BODY 2048
#define HISTORY_MAX_POINTS 400

static int prebuffer_len = 512;

bool lottup_api_reject_if_locked(httpd_req_t * req)
{
    if (lottup_security_is_unlocked()) return false;
    set_cors_headers(req);
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_sendstr(req, "Locked. Unlock it on the Lottup settings page first.");
    return true;
}

static bool contains_ci(const char * haystack, const char * needle)
{
    size_t n = strlen(needle);
    for (const char * p = haystack; *p; p++) {
        if (strncasecmp(p, needle, n) == 0) return true;
    }
    return false;
}

bool lottup_api_touches_payout(const cJSON * root)
{
    for (const cJSON * item = root ? root->child : NULL; item; item = item->next) {
        if (item->string && (contains_ci(item->string, "pool") || contains_ci(item->string, "stratum"))) return true;
    }
    return false;
}

static cJSON * read_json_body(httpd_req_t * req)
{
    int total = req->content_len;
    if (total <= 0 || total > MAX_BODY) return NULL;
    char * buf = malloc(total + 1);
    if (!buf) return NULL;
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, buf + got, total - got);
        if (r <= 0) {
            free(buf);
            return NULL;
        }
        got += r;
    }
    buf[total] = '\0';
    cJSON * root = cJSON_Parse(buf);
    free(buf);
    return root;
}

static esp_err_t send_json(httpd_req_t * req, cJSON * root)
{
    if (!root) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Memory allocation failed");
        return ESP_OK;
    }
    httpd_resp_set_type(req, "application/json");
    esp_err_t res = HTTP_send_json(req, root, &prebuffer_len);
    cJSON_Delete(root);
    return res;
}

#define KEY_EL_PRICE    LOTTUP_KEY_EL_PRICE
#define KEY_EL_CHEAP    LOTTUP_KEY_EL_CHEAP
#define KEY_EL_CURRENCY LOTTUP_KEY_EL_CURRENCY

static void electricity_json(cJSON * root)
{
    char cur[8];
    cJSON * e = cJSON_AddObjectToObject(root, "electricity");
    cJSON_AddNumberToObject(e, "price", lottup_config_get_float(KEY_EL_PRICE, 0));
    cJSON_AddNumberToObject(e, "cheapPrice", lottup_config_get_float(KEY_EL_CHEAP, 0));
    lottup_config_get_str(KEY_EL_CURRENCY, cur, sizeof(cur), "€");
    cJSON_AddStringToObject(e, "currency", cur);
}

static bool electricity_apply(cJSON * root)
{
    cJSON * e = cJSON_GetObjectItem(root, "electricity");
    if (!cJSON_IsObject(e)) return true;
    cJSON * price = cJSON_GetObjectItem(e, "price");
    cJSON * cheap = cJSON_GetObjectItem(e, "cheapPrice");
    cJSON * cur = cJSON_GetObjectItem(e, "currency");
    if (cJSON_IsNumber(price) && (price->valuedouble < 0 || price->valuedouble > 10)) return false;
    if (cJSON_IsNumber(cheap) && (cheap->valuedouble < 0 || cheap->valuedouble > 10)) return false;
    if (cJSON_IsString(cur) && strlen(cur->valuestring) >= 8) return false;
    if (cJSON_IsNumber(price)) lottup_config_set_float(KEY_EL_PRICE, (float) price->valuedouble);
    if (cJSON_IsNumber(cheap)) lottup_config_set_float(KEY_EL_CHEAP, (float) cheap->valuedouble);
    if (cJSON_IsString(cur)) lottup_config_set_str(KEY_EL_CURRENCY, cur->valuestring[0] ? cur->valuestring : "€");
    return true;
}

static cJSON * settings_json(void)
{
    cJSON * root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON_AddBoolToObject(root, "hasPassword", lottup_security_has_password());
    cJSON_AddBoolToObject(root, "unlocked", lottup_security_is_unlocked());
    cJSON_AddNumberToObject(root, "unlockSecondsLeft", lottup_security_unlock_seconds_left());
    lottup_alerts_settings_json(root);
    lottup_schedule_settings_json(root);
    lottup_watchdog_settings_json(root);
    electricity_json(root);
    lottup_summary_settings_json(root);
    lottup_quiet_settings_json(root);
    lottup_payout_settings_json(root);
    lottup_health_settings_json(root);
    lottup_netwatch_settings_json(root);
    lottup_achievements_settings_json(root);
    lottup_screen_settings_json(root);
    lottup_update_settings_json(root);
    lottup_pools_settings_json(root);
    lottup_peers_settings_json(root);
    return root;
}

// ---------------------------------------------------------------------------
// Backup: every ESP-Miner setting the API knows about (except the Wi-Fi
// password), the pools with their passwords, and the Lottup settings. A
// restore sends these back through PATCH /api/system and POST
// /api/lottup/settings, so the normal validation applies.
// ---------------------------------------------------------------------------

static cJSON * backup_json(void)
{
    cJSON * root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON_AddNumberToObject(root, "lottupBackup", 1);
    cJSON_AddStringToObject(root, "firmware", esp_app_get_description()->version);
    cJSON_AddNumberToObject(root, "created", (double) time(NULL));

    cJSON * settings = cJSON_AddObjectToObject(root, "settings");
    for (NvsConfigKey key = 0; key < NVS_CONFIG_COUNT; key++) {
        Settings * s = nvs_config_get_settings(key);
        if (!s || !s->rest_name || key == NVS_CONFIG_POOL || key == NVS_CONFIG_WIFI_PASS) continue;
        switch (s->type) {
            case TYPE_STR: {
                char * v = nvs_config_get_string(key);
                cJSON_AddStringToObject(settings, s->rest_name, v ? v : "");
                free(v);
                break;
            }
            case TYPE_U16:   cJSON_AddNumberToObject(settings, s->rest_name, nvs_config_get_u16(key)); break;
            case TYPE_I32:   cJSON_AddNumberToObject(settings, s->rest_name, nvs_config_get_i32(key)); break;
            case TYPE_U64:   cJSON_AddNumberToObject(settings, s->rest_name, (double) nvs_config_get_u64(key)); break;
            case TYPE_FLOAT: cJSON_AddNumberToObject(settings, s->rest_name, nvs_config_get_float(key)); break;
            case TYPE_BOOL:  cJSON_AddNumberToObject(settings, s->rest_name, nvs_config_get_bool(key) ? 1 : 0); break;
        }
    }

    cJSON * pools = cJSON_AddArrayToObject(settings, "pools");
    for (int i = 0; i < MAX_POOLS; i++) {
        char * json = nvs_config_get_string_indexed(NVS_CONFIG_POOL, i);
        cJSON * pool = json && json[0] ? cJSON_Parse(json) : NULL;
        free(json);
        if (!pool) continue;
        cJSON_DeleteItemFromObject(pool, "id");
        cJSON_AddNumberToObject(pool, "id", i);
        cJSON_AddItemToArray(pools, pool);
    }

    cJSON * lottup = cJSON_AddObjectToObject(root, "lottup");
    lottup_alerts_settings_json(lottup);
    lottup_schedule_settings_json(lottup);
    lottup_watchdog_settings_json(lottup);
    electricity_json(lottup);
    lottup_summary_settings_json(lottup);
    lottup_quiet_settings_json(lottup);
    lottup_payout_settings_json(lottup);
    lottup_health_settings_json(lottup);
    lottup_netwatch_settings_json(lottup);
    lottup_achievements_settings_json(lottup);
    lottup_screen_settings_json(lottup);
    lottup_update_settings_json(lottup);
    lottup_pools_settings_json(lottup);
    lottup_peers_settings_json(lottup);
    char token[96];
    lottup_alerts_get_telegram_token(token, sizeof(token));
    cJSON * alerts = cJSON_GetObjectItem(lottup, "alerts");
    if (alerts) cJSON_ReplaceItemInObject(alerts, "telegramToken", cJSON_CreateString(token));
    // Status fields are not settings
    cJSON * sch = cJSON_GetObjectItem(lottup, "schedule");
    if (sch) { cJSON_DeleteItemFromObject(sch, "active"); cJSON_DeleteItemFromObject(sch, "localTime"); }
    cJSON * wd = cJSON_GetObjectItem(lottup, "watchdog");
    if (wd) cJSON_DeleteItemFromObject(wd, "lastEvent");
    cJSON * q = cJSON_GetObjectItem(lottup, "quiet");
    if (q) { cJSON_DeleteItemFromObject(q, "active"); cJSON_DeleteItemFromObject(q, "lastEvent"); }
    cJSON * po = cJSON_GetObjectItem(lottup, "payout");
    if (po) { cJSON_DeleteItemFromObject(po, "state"); cJSON_DeleteItemFromObject(po, "detail"); cJSON_DeleteItemFromObject(po, "pool"); }
    cJSON_DeleteItemFromObject(lottup, "closestCall");
    cJSON * hl = cJSON_GetObjectItem(lottup, "health");
    if (hl) { cJSON_DeleteItemFromObject(hl, "lastEvent"); cJSON_DeleteItemFromObject(hl, "cooling"); }
    cJSON * scr = cJSON_GetObjectItem(lottup, "screen");
    if (scr) cJSON_DeleteItemFromObject(scr, "offNow");
    cJSON * upd = cJSON_GetObjectItem(lottup, "updates");
    if (upd) cJSON_DeleteItemFromObject(upd, "pending");

    cJSON * status = AUTOTUNE_status_json();
    cJSON * kt = status ? cJSON_GetObjectItem(status, "keepTuned") : NULL;
    cJSON_AddBoolToObject(root, "keepTuned", kt && cJSON_IsTrue(cJSON_GetObjectItem(kt, "enabled")));
    cJSON_Delete(status);
    return root;
}

static uint32_t query_u32(httpd_req_t * req, const char * key, uint32_t fallback)
{
    char query[64], value[16];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) return fallback;
    if (httpd_query_key_value(query, key, value, sizeof(value)) != ESP_OK) return fallback;
    return (uint32_t) strtoul(value, NULL, 10);
}

static bool path_is(httpd_req_t * req, const char * path)
{
    size_t n = strlen(path);
    return strncmp(req->uri, path, n) == 0 && (req->uri[n] == '\0' || req->uri[n] == '?');
}

static esp_err_t GET_lottup(httpd_req_t * req)
{
    if (is_network_allowed(req) != ESP_OK) return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    if (set_cors_headers(req) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_OK;
    }

    if (path_is(req, "/api/lottup/settings")) return send_json(req, settings_json());
    if (path_is(req, "/api/lottup/ping")) return send_json(req, lottup_peers_ping_json());
    if (path_is(req, "/api/lottup/candidates")) return send_json(req, lottup_candidates_json());
    if (path_is(req, "/api/lottup/pools")) return send_json(req, lottup_pools_list());
    if (path_is(req, "/api/lottup/backup")) {
        if (lottup_api_reject_if_locked(req)) return ESP_OK;
        httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"lottup-backup.json\"");
        return send_json(req, backup_json());
    }
    if (path_is(req, "/api/lottup/update/check")) return send_json(req, lottup_update_check());
    if (path_is(req, "/api/lottup/update/status")) return send_json(req, lottup_update_status());
    if (path_is(req, "/api/lottup/network")) return send_json(req, lottup_netwatch_json());
    if (path_is(req, "/api/lottup/events")) return send_json(req, lottup_events_json());
    if (path_is(req, "/api/lottup/achievements")) return send_json(req, lottup_achievements_json());
    if (path_is(req, "/api/lottup/history/lost")) {
        return send_json(req, lottup_history_lost_json(query_u32(req, "hours", 720)));
    }
    if (path_is(req, "/api/lottup/history")) {
        uint32_t hours = query_u32(req, "hours", 168);
        return send_json(req, lottup_history_json(hours, HISTORY_MAX_POINTS));
    }
    if (path_is(req, "/api/lottup/history/period")) {
        return send_json(req, lottup_history_period_json(query_u32(req, "from", 0), query_u32(req, "to", UINT32_MAX)));
    }

    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
    return ESP_OK;
}

static esp_err_t POST_lottup(httpd_req_t * req)
{
    if (is_network_allowed(req) != ESP_OK) return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Unauthorized");
    if (set_cors_headers(req) != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_OK;
    }

    if (path_is(req, "/api/lottup/lock")) {
        lottup_security_lock();
        return send_json(req, settings_json());
    }

    if (path_is(req, "/api/lottup/update/install")) {
        if (lottup_api_reject_if_locked(req)) return ESP_OK;
        if (!lottup_update_install()) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Check for updates first");
            return ESP_OK;
        }
        return send_json(req, lottup_update_status());
    }

    if (path_is(req, "/api/lottup/cooling/reset")) {
        lottup_health_reset_cooling();
        return send_json(req, settings_json());
    }

    if (path_is(req, "/api/lottup/watchdog/test")) {
        lottup_watchdog_test();
        return send_json(req, settings_json());
    }

    if (path_is(req, "/api/lottup/summary/test")) {
        if (!lottup_summary_send_now()) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "The clock isn't set yet, try again in a minute");
            return ESP_OK;
        }
        return send_json(req, settings_json());
    }

    if (path_is(req, "/api/lottup/alerts/test")) {
        if (!lottup_alerts_test()) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Set up ntfy or Telegram first");
            return ESP_OK;
        }
        return send_json(req, settings_json());
    }

    cJSON * body = read_json_body(req);
    if (!body) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_OK;
    }

    esp_err_t res = ESP_OK;

    if (path_is(req, "/api/lottup/unlock")) {
        cJSON * pw = cJSON_GetObjectItem(body, "password");
        if (!cJSON_IsString(pw) || !lottup_security_unlock(pw->valuestring)) {
            ESP_LOGW(TAG, "Wrong unlock password");
            httpd_resp_set_status(req, "403 Forbidden");
            httpd_resp_set_type(req, "text/plain");
            httpd_resp_sendstr(req, "Wrong password");
        } else {
            res = send_json(req, settings_json());
        }
    } else if (path_is(req, "/api/lottup/password")) {
        if (!lottup_api_reject_if_locked(req)) {
            cJSON * pw = cJSON_GetObjectItem(body, "password");
            if (cJSON_IsString(pw) && strlen(pw->valuestring) > 0 && strlen(pw->valuestring) < 6) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Use at least 6 characters");
            } else if (cJSON_IsString(pw) && strlen(pw->valuestring) > 64) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Use at most 64 characters");
            } else {
                lottup_security_set_password(cJSON_IsString(pw) ? pw->valuestring : "");
                res = send_json(req, settings_json());
            }
        }
    } else if (path_is(req, "/api/lottup/pools/test")) {
        // One server per request, so the web server isn't held up for long
        cJSON * host = cJSON_GetObjectItem(body, "host");
        cJSON * port = cJSON_GetObjectItem(body, "port");
        bool known = false;
        cJSON * r = cJSON_IsString(host) && cJSON_IsNumber(port)
                        ? lottup_pools_test(host->valuestring, (uint16_t) port->valueint, &known) : NULL;
        if (r) res = send_json(req, r);
        else if (!known) httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "That server isn't on the list");
        else httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not run the pool test right now");
    } else if (path_is(req, "/api/lottup/screen/wake")) {
        // As long as the Sleep setting (display timeout, in minutes) says;
        // a minute when the screen is set to always off or always on.
        cJSON * secs = cJSON_GetObjectItem(body, "seconds");
        int32_t timeout = nvs_config_get_i32(NVS_CONFIG_DISPLAY_TIMEOUT);
        int seconds = cJSON_IsNumber(secs) ? secs->valueint : timeout > 0 ? timeout * 60 : 60;
        lottup_screen_wake(seconds);
        cJSON * out = cJSON_CreateObject();
        cJSON_AddNumberToObject(out, "seconds", seconds);
        res = send_json(req, out);
    } else if (path_is(req, "/api/lottup/screen/sleep")) {
        lottup_screen_sleep();
        cJSON * out = cJSON_CreateObject();
        cJSON_AddBoolToObject(out, "asleep", true);
        res = send_json(req, out);
    } else if (path_is(req, "/api/lottup/settings")) {
        if (!lottup_api_reject_if_locked(req)) {
            if (!lottup_schedule_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "A schedule value is out of range");
            } else if (!lottup_watchdog_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Watchdog: use 10-95% and 2-120 minutes");
            } else if (!lottup_payout_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Payout check: minimum share 50-100%");
            } else if (!lottup_health_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid hardware health settings");
            } else if (!lottup_quiet_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Quiet mode: fan cap 20-100%");
            } else if (!lottup_summary_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Summary time is out of range");
            } else if (!lottup_screen_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Screen schedule: times must be within the day");
            } else if (!lottup_update_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Automatic updates: install time must be within the day");
            } else if (!lottup_pools_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Your own server: use an address like 192.168.1.20:3333");
            } else if (!lottup_peers_apply_json(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Your own server: use an address like 192.168.1.20:3333");
            } else if (!electricity_apply(body)) {
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Electricity: prices from 0 to 10 per kWh, currency up to 7 characters");
            } else {
                lottup_alerts_apply_json(body);
                lottup_netwatch_apply_json(body);
                lottup_achievements_apply_json(body);
                res = send_json(req, settings_json());
            }
        }
    } else {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");
    }

    cJSON_Delete(body);
    return res;
}

void lottup_api_register(httpd_handle_t server, void * user_ctx)
{
    httpd_uri_t get_uri = {
        .uri = "/api/lottup/*",
        .method = HTTP_GET,
        .handler = GET_lottup,
        .user_ctx = user_ctx,
    };
    httpd_register_uri_handler(server, &get_uri);

    httpd_uri_t post_uri = {
        .uri = "/api/lottup/*",
        .method = HTTP_POST,
        .handler = POST_lottup,
        .user_ctx = user_ctx,
    };
    httpd_register_uri_handler(server, &post_uri);
}
