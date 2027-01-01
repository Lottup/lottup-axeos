#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "global_state.h"

#include "lottup_alerts.h"
#include "lottup_config.h"
#include "lottup_netwatch.h"
#include "lottup_summary.h"
#include "lottup_telegram.h"

static const char * TAG = "lottup_telegram";

#define POLL_MS         12000   // plus up to 6 s, so the miners of a home don't all ask at once
#define BACK_OFF_MS     30000   // after Telegram refused or didn't answer
#define FRESH_S         120     // older messages are never acted on

static GlobalState * GLOBAL_STATE;

static char response[3072];
static int response_len;

bool lottup_telegram_parse(const char * text, char * command, size_t command_len, char * target, size_t target_len)
{
    command[0] = target[0] = '\0';
    if (!text || text[0] != '/') return false;
    const char * p = text + 1;
    size_t n = 0;
    while (*p && !isspace((unsigned char) *p) && *p != '@') {
        if (n + 1 < command_len) command[n++] = (char) tolower((unsigned char) *p);
        p++;
    }
    command[n] = '\0';
    while (*p && !isspace((unsigned char) *p)) p++;     // "@my_bot"
    while (isspace((unsigned char) *p)) p++;
    n = 0;
    while (*p && !isspace((unsigned char) *p)) {
        if (n + 1 < target_len) target[n++] = *p;
        p++;
    }
    target[n] = '\0';
    return command[0] != '\0';
}

bool lottup_telegram_allowed(const char * list, const char * id)
{
    size_t n = id ? strlen(id) : 0;
    if (!n || !list) return false;
    const char * p = list;
    while (*p) {
        while (*p && !isdigit((unsigned char) *p)) p++;
        const char * start = p;
        while (isdigit((unsigned char) *p)) p++;
        if ((size_t) (p - start) == n && strncmp(start, id, n) == 0) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// The people of the chat
// ---------------------------------------------------------------------------

#define SEEN_MAX        8
#define MEMBERS_BYTES   16384   // Telegram's answer with the administrators

typedef struct {
    char id[24];
    char name[64];
    char username[36];
} person_t;

// Who sent something since this miner started, newest last
static person_t seen[SEEN_MAX];
static int seen_count;
static portMUX_TYPE seen_lock = portMUX_INITIALIZER_UNLOCKED;

// False for a bot or when Telegram didn't say who it is
static bool read_person(const cJSON * user, person_t * person)
{
    const cJSON * id = cJSON_GetObjectItem(user, "id");
    if (!cJSON_IsNumber(id) || cJSON_IsTrue(cJSON_GetObjectItem(user, "is_bot"))) return false;
    const cJSON * first = cJSON_GetObjectItem(user, "first_name");
    const cJSON * last = cJSON_GetObjectItem(user, "last_name");
    const cJSON * username = cJSON_GetObjectItem(user, "username");
    snprintf(person->id, sizeof(person->id), "%.0f", id->valuedouble);
    snprintf(person->name, sizeof(person->name), "%s%s%s", cJSON_IsString(first) ? first->valuestring : "",
             cJSON_IsString(last) ? " " : "", cJSON_IsString(last) ? last->valuestring : "");
    strlcpy(person->username, cJSON_IsString(username) ? username->valuestring : "", sizeof(person->username));
    return true;
}

static void remember(const cJSON * user)
{
    person_t person;
    if (!read_person(user, &person)) return;
    taskENTER_CRITICAL(&seen_lock);
    int at = 0;
    while (at < seen_count && strcmp(seen[at].id, person.id) != 0) at++;
    if (at == seen_count && seen_count == SEEN_MAX) at = 0;     // full: the oldest goes
    if (at < seen_count) {
        memmove(&seen[at], &seen[at + 1], (seen_count - at - 1) * sizeof(person_t));
        seen_count--;
    }
    seen[seen_count++] = person;
    taskEXIT_CRITICAL(&seen_lock);
}

static void add_member(cJSON * members, const person_t * person, bool admin)
{
    const cJSON * have;
    cJSON_ArrayForEach(have, members) {
        const cJSON * id = cJSON_GetObjectItem(have, "id");
        if (cJSON_IsString(id) && strcmp(id->valuestring, person->id) == 0) return;
    }
    cJSON * member = cJSON_CreateObject();
    cJSON_AddStringToObject(member, "id", person->id);
    cJSON_AddStringToObject(member, "name", person->name);
    cJSON_AddStringToObject(member, "username", person->username);
    cJSON_AddBoolToObject(member, "admin", admin);
    cJSON_AddItemToArray(members, member);
}

typedef struct {
    char * text;
    int len;
} body_t;

static esp_err_t on_members(esp_http_client_event_t * event)
{
    body_t * body = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_DATA) {
        int room = MEMBERS_BYTES - 1 - body->len;
        int n = event->data_len < room ? event->data_len : room;
        if (n > 0) {
            memcpy(body->text + body->len, event->data, n);
            body->len += n;
            body->text[body->len] = '\0';
        }
    }
    return ESP_OK;
}

cJSON * lottup_telegram_members_json(void)
{
    cJSON * out = cJSON_CreateObject();
    cJSON * members = cJSON_AddArrayToObject(out, "members");
    if (!members) {
        cJSON_Delete(out);
        return NULL;
    }

    char token[96], chat[32];
    lottup_alerts_get_telegram_token(token, sizeof(token));
    lottup_alerts_get_telegram_chat(chat, sizeof(chat));
    body_t body = { .text = token[0] && chat[0] ? malloc(MEMBERS_BYTES) : NULL };
    if (!token[0] || !chat[0]) {
        cJSON_AddStringToObject(out, "error", "Save the bot token and the chat ID first");
    } else if (!body.text) {
        cJSON_AddStringToObject(out, "error", "Not enough memory");
    } else {
        char url[224];
        bool named = chat[0] == '@';
        snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/getChatAdministrators?chat_id=%s%s", token, named ? "%40" : "", chat + named);
        esp_http_client_config_t config = {
            .url = url,
            .timeout_ms = 10000,
            .crt_bundle_attach = esp_crt_bundle_attach,
            .event_handler = on_members,
            .user_data = &body,
        };
        body.text[0] = '\0';
        esp_http_client_handle_t client = esp_http_client_init(&config);
        esp_err_t err = client ? esp_http_client_perform(client) : ESP_FAIL;
        if (client) esp_http_client_cleanup(client);

        cJSON * root = err == ESP_OK ? cJSON_Parse(body.text) : NULL;
        const cJSON * list = cJSON_GetObjectItem(root, "result");
        const cJSON * description = cJSON_GetObjectItem(root, "description");
        if (cJSON_IsArray(list)) {
            const cJSON * item;
            cJSON_ArrayForEach(item, list) {
                person_t person;
                if (read_person(cJSON_GetObjectItem(item, "user"), &person)) add_member(members, &person, true);
            }
        } else if (cJSON_IsString(description)) {
            cJSON_AddStringToObject(out, "error", description->valuestring);    // "Bad Request: chat not found"
        } else {
            cJSON_AddStringToObject(out, "error", body.len >= MEMBERS_BYTES - 1 ? "The list of administrators is too long for the miner"
                                                                                 : "Telegram didn't answer");
        }
        cJSON_Delete(root);
    }
    free(body.text);

    // Not on the stack: the web server's is small and the question above used it
    person_t * copy = malloc(sizeof(seen));
    if (copy) {
        taskENTER_CRITICAL(&seen_lock);
        int count = seen_count;
        memcpy(copy, seen, sizeof(seen));
        taskEXIT_CRITICAL(&seen_lock);
        for (int i = count - 1; i >= 0; i--) add_member(members, &copy[i], false);
        free(copy);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Answering
// ---------------------------------------------------------------------------

static void say(const char * format, ...)
{
    char text[480];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    lottup_alerts_telegram_text(text);
}

// The same sentence in the language chosen for Telegram
#define L(english, portuguese) (lottup_alerts_portuguese() ? (portuguese) : (english))

static const char * my_name(void)
{
    const char * name = GLOBAL_STATE->SYSTEM_MODULE.mdns_hostname;
    return name[0] ? name : "bitaxe";
}

static void format_hashrate(double ghs, char * buf, size_t len)
{
    if (ghs >= 1000) snprintf(buf, len, "%.2f TH/s", ghs / 1000);
    else snprintf(buf, len, "%.0f GH/s", ghs);
}

static void format_uptime(char * buf, size_t len)
{
    int64_t s = (esp_timer_get_time() - GLOBAL_STATE->SYSTEM_MODULE.start_time_us) / 1000000;
    if (s >= 86400) snprintf(buf, len, "%lldd %lldh", (long long) (s / 86400), (long long) (s % 86400 / 3600));
    else if (s >= 3600) snprintf(buf, len, "%lldh %lldm", (long long) (s / 3600), (long long) (s % 3600 / 60));
    else snprintf(buf, len, "%lldm", (long long) (s / 60));
}

static const PoolConfig * current_pool(void)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    int index = sys->is_using_fallback ? sys->secondary_pool_index : sys->primary_pool_index;
    return index < MAX_POOLS ? &sys->pools[index] : NULL;
}

static void say_status(void)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    PowerManagementModule * power = &GLOBAL_STATE->POWER_MANAGEMENT_MODULE;
    char hashrate[24], uptime[24];
    format_hashrate(sys->hashrate_10m > 0 ? sys->hashrate_10m : sys->current_hashrate, hashrate, sizeof(hashrate));
    format_uptime(uptime, sizeof(uptime));

    const char * state = sys->hardware_fault ? L("\n⚠ Hardware fault", "\n⚠ Falha de hardware")
                       : sys->overheat_mode ? L("\n⚠ Overheated", "\n⚠ Sobreaquecido")
                       : sys->mining_paused ? L("\n⏸ Mining is paused", "\n⏸ A mineração está em pausa")
                       : sys->pools_unavailable ? L("\n⚠ No pool can be reached", "\n⚠ Nenhuma pool acessível")
                       : sys->is_using_fallback ? L("\n⚠ On the fallback pool", "\n⚠ Na pool de reserva")
                       : "";
    const PoolConfig * pool = current_pool();
    say(L("⛏ %s\n• %s\n• %.0f °C, %.1f W\n• Running for %s\n• Pool: %s%s",
          "⛏ %s\n• %s\n• %.0f °C, %.1f W\n• A funcionar há %s\n• Pool: %s%s"),
        my_name(), hashrate, power->chip_temp_avg, power->power, uptime,
        pool && pool->url ? pool->url : L("none", "nenhuma"), state);
}

static void say_best(void)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    say(L("🏆 %s\n• Best share ever: %s\n• Since the last restart: %s%s",
          "🏆 %s\n• Melhor share de sempre: %s\n• Desde o último reinício: %s%s"),
        my_name(), sys->best_diff_string, sys->best_session_diff_string,
        sys->block_found > 0 ? L("\n🎉 It has found a block!", "\n🎉 Encontrou um bloco!") : "");
}

static void say_pool(void)
{
    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    const PoolConfig * pool = current_pool();
    say(L("🏊 %s\n• %s:%u (%s)\n• Shares: %llu accepted, %llu rejected",
          "🏊 %s\n• %s:%u (%s)\n• Shares: %llu aceites, %llu rejeitadas"),
        my_name(), pool && pool->url ? pool->url : L("none", "nenhuma"), pool ? pool->port : 0,
        sys->is_using_fallback ? L("fallback pool", "pool de reserva") : L("main pool", "pool principal"),
        (unsigned long long) sys->shares_accepted, (unsigned long long) sys->shares_rejected);
}

// " ($153,554)", or nothing when the price isn't known
static void in_dollars(double btc, double price, char * buf, size_t len)
{
    buf[0] = '\0';
    if (price <= 0) return;
    char digits[24], grouped[32];
    snprintf(digits, sizeof(digits), "%.0f", btc * price);
    int n = (int) strlen(digits), g = 0;
    for (int i = 0; i < n; i++) {
        if (i && (n - i) % 3 == 0) grouped[g++] = lottup_alerts_portuguese() ? ' ' : ',';
        grouped[g++] = digits[i];
    }
    grouped[g] = '\0';
    snprintf(buf, len, " ($%s)", grouped);
}

// Where a found block would go, read from the work the pool hands out, with
// the amounts in dollars at the price of this moment
static void say_payout(void)
{
    const PoolConfig * pool = current_pool();
    char address[96];
    strlcpy(address, pool && pool->user ? pool->user : "", sizeof(address));
    char * worker = strchr(address, '.');
    if (worker) *worker = '\0';

    double total = GLOBAL_STATE->coinbase_value_total_satoshis / 1e8;
    double mine = GLOBAL_STATE->coinbase_value_user_satoshis / 1e8;
    double price = 0;
    if (total > 0) lottup_netwatch_price("USD", &price);
    char rest[320], total_usd[40], mine_usd[40], fee_usd[40];
    in_dollars(total, price, total_usd, sizeof(total_usd));
    in_dollars(mine, price, mine_usd, sizeof(mine_usd));
    in_dollars(total - mine, price, fee_usd, sizeof(fee_usd));
    if (total <= 0) {
        snprintf(rest, sizeof(rest), "%s", L("• The pool's work doesn't show where a block would go (\"Decode coinbase\" is off, or no work yet)",
                                             "• O trabalho da pool não mostra para onde iria um bloco (\"Decode coinbase\" desligado, ou ainda sem trabalho)"));
    } else if (mine <= 0) {
        snprintf(rest, sizeof(rest), L("⚠ None of the %.4f BTC%s of a block would go to this address", "⚠ Nada dos %.4f BTC%s de um bloco iria para este endereço"), total, total_usd);
    } else if (total - mine > 0) {
        snprintf(rest, sizeof(rest), L("• A block now pays you %.4f BTC%s\n• The whole block: %.4f BTC%s\n• Pool fee: %.4f BTC%s, %.1f%%",
                                       "• Um bloco paga-te agora %.4f BTC%s\n• O bloco inteiro: %.4f BTC%s\n• Taxa da pool: %.4f BTC%s, %.1f%%"),
                 mine, mine_usd, total, total_usd, total - mine, fee_usd, 100 * (total - mine) / total);
    } else {
        snprintf(rest, sizeof(rest), L("• A block now pays you all of it: %.4f BTC%s\n• No pool fee",
                                       "• Um bloco paga-te agora tudo: %.4f BTC%s\n• Sem taxa da pool"), mine, mine_usd);
    }
    char rate[96] = "";
    if (price > 0) {
        snprintf(rate, sizeof(rate), L("\n• At $%.0f for 1 BTC", "\n• A $%.0f por 1 BTC"), price);
    }
    say(L("💰 %s\n• Address: %s\n%s%s", "💰 %s\n• Endereço: %s\n%s%s"), my_name(), address[0] ? address : "?", rest, rate);
}

static void say_help(void)
{
    say(L("⛏ %s listens to:\n"
          "/status, /best, /pool, /payout, /summary, /version\n"
          "/pause, /resume, /restart\n"
          "Add a miner's name to ask one miner: /status %s\n"
          "The last three need a name or \"all\", and only work for the people allowed on the Lottup settings page: /restart %s",
          "⛏ %s responde a:\n"
          "/estado, /melhor, /pool, /pagamento, /resumo, /versao\n"
          "/pausar, /retomar, /reiniciar\n"
          "Junta o nome de um mineiro para perguntar só a esse: /estado %s\n"
          "Os três últimos precisam de um nome ou de \"todos\", e só funcionam para as pessoas autorizadas na página Definições Lottup: /reiniciar %s"),
        my_name(), my_name(), my_name());
}

static esp_err_t on_http(esp_http_client_event_t * event)
{
    if (event->event_id == HTTP_EVENT_ON_DATA) {
        int room = (int) sizeof(response) - 1 - response_len;
        int n = event->data_len < room ? event->data_len : room;
        if (n > 0) {
            memcpy(response + response_len, event->data, n);
            response_len += n;
            response[response_len] = '\0';
        }
    }
    return ESP_OK;
}

// True when the bot's command list is empty or already ours. A list that
// something else gave the bot is never replaced.
static bool list_is_ours(const char * token)
{
    char url[160];
    snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/getMyCommands", token);
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = on_http,
    };
    esp_http_client_handle_t asking = esp_http_client_init(&config);
    if (!asking) return false;
    response_len = 0;
    response[0] = '\0';
    bool answered = esp_http_client_perform(asking) == ESP_OK && esp_http_client_get_status_code(asking) == 200;
    esp_http_client_cleanup(asking);
    if (!answered) return false;

    cJSON * root = cJSON_Parse(response);
    const cJSON * list = cJSON_GetObjectItem(root, "result");
    bool ours = cJSON_IsArray(list) && cJSON_GetArraySize(list) == 0;
    const cJSON * item;
    cJSON_ArrayForEach(item, list) {
        const cJSON * name = cJSON_GetObjectItem(item, "command");
        if (cJSON_IsString(name) && (!strcmp(name->valuestring, "payout") || !strcmp(name->valuestring, "pagamento"))) ours = true;
    }
    cJSON_Delete(root);
    return ours;
}

// Tells Telegram which commands exist, so its apps list them after typing "/"
// (in a private chat with the bot or in a group; channels never show the list)
static bool register_commands(void)
{
    static const char * const list[][3] = {
        { "status", "Hashrate, temperature, power and pool of every miner", "estado|Hashrate, temperatura, consumo e pool de cada mineiro" },
        { "best", "Best share ever and since the last restart", "melhor|Melhor share de sempre e desde o último reinício" },
        { "pool", "The pool and the shares it accepted", "pool|A pool e as shares que aceitou" },
        { "payout", "Where a found block would go, and the pool's fee", "pagamento|Para onde iria um bloco, e a taxa da pool" },
        { "summary", "The daily summary, now", "resumo|O resumo diário, agora" },
        { "version", "The version every miner runs", "versao|A versão de cada mineiro" },
        { "pause", "Pause mining: add a miner's name or all", "pausar|Pausar a mineração: junta o nome de um mineiro ou todos" },
        { "resume", "Mine again: add a miner's name or all", "retomar|Voltar a minerar: junta o nome de um mineiro ou todos" },
        { "restart", "Restart: add a miner's name or all", "reiniciar|Reiniciar: junta o nome de um mineiro ou todos" },
        { "help", "What the miners listen to", "ajuda|Ao que os mineiros respondem" },
    };
    bool portuguese = lottup_alerts_portuguese();
    cJSON * root = cJSON_CreateObject();
    cJSON * commands = cJSON_AddArrayToObject(root, "commands");
    for (size_t i = 0; commands && i < sizeof(list) / sizeof(list[0]); i++) {
        char name[16];
        const char * description = list[i][1];
        strlcpy(name, list[i][0], sizeof(name));
        if (portuguese) {
            const char * bar = strchr(list[i][2], '|');
            snprintf(name, sizeof(name), "%.*s", (int) (bar - list[i][2]), list[i][2]);
            description = bar + 1;
        }
        cJSON * item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "command", name);
        cJSON_AddStringToObject(item, "description", description);
        cJSON_AddItemToArray(commands, item);
    }
    char * body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    bool done = body && lottup_alerts_telegram_call("setMyCommands", body);
    free(body);
    return done;
}

static void handle(const char * text, const cJSON * from)
{
    char command[16], target[40];
    if (!lottup_telegram_parse(text, command, sizeof(command), target, sizeof(target))) return;

    // Other names for the same command; the answer says what was typed
    static const char * const same[][2] = {
        { "estado", "status" }, { "pagamento", "payout" }, { "melhor", "best" }, { "resumo", "summary" }, { "versao", "version" }, { "ajuda", "help" },
        { "pausar", "pause" }, { "retomar", "resume" }, { "reiniciar", "restart" },
    };
    char typed[16];
    strlcpy(typed, command, sizeof(typed));
    for (size_t i = 0; i < sizeof(same) / sizeof(same[0]); i++) {
        if (!strcmp(command, same[i][0])) strlcpy(command, same[i][1], sizeof(command));
    }

    bool all = strcasecmp(target, "all") == 0 || strcasecmp(target, "todos") == 0;
    if (target[0] && !all && strcasecmp(target, my_name()) != 0) return;   // for another miner

    SystemModule * sys = &GLOBAL_STATE->SYSTEM_MODULE;
    bool changes = !strcmp(command, "pause") || !strcmp(command, "resume") || !strcmp(command, "restart");
    if (changes && !target[0]) {
        say(L("%s: which miner? /%s %s, or /%s all", "%s: qual mineiro? /%s %s, ou /%s todos"), my_name(), typed, my_name(), typed);
        return;
    }
    if (changes) {
        // Only the people chosen on the settings page. A channel post has no sender.
        char id[24] = "", allowed[160];
        const cJSON * from_id = cJSON_GetObjectItem(from, "id");
        if (cJSON_IsNumber(from_id)) snprintf(id, sizeof(id), "%.0f", from_id->valuedouble);
        lottup_config_get_str(LOTTUP_KEY_TG_ALLOWED, allowed, sizeof(allowed), "");
        if (!lottup_telegram_allowed(allowed, id)) {
            ESP_LOGW(TAG, "/%s refused: user %s isn't on the list", command, id[0] ? id : "unknown");
            if (id[0]) {
                say(L("⛔ %s: not allowed. /%s is only for the Telegram user IDs listed on this miner's Lottup settings page. Yours is %s.",
                      "⛔ %s: não permitido. /%s é só para os IDs de utilizador do Telegram indicados na página Definições Lottup deste mineiro. O teu é %s."),
                    my_name(), typed, id);
            } else {
                say(L("⛔ %s: not allowed. /%s only works for a person on the list, not from a channel.",
                      "⛔ %s: não permitido. /%s só funciona para uma pessoa da lista, não a partir de um canal."), my_name(), typed);
            }
            return;
        }
    }

    ESP_LOGI(TAG, "Command from Telegram: /%s %s", command, target);
    if (!strcmp(command, "status")) {
        say_status();
    } else if (!strcmp(command, "best")) {
        say_best();
    } else if (!strcmp(command, "pool")) {
        say_pool();
    } else if (!strcmp(command, "payout")) {
        say_payout();
    } else if (!strcmp(command, "summary")) {
        if (!lottup_summary_send_now()) say(L("%s: the clock isn't set yet, try again in a minute", "%s: o relógio ainda não está certo, tenta daqui a um minuto"), my_name());
    } else if (!strcmp(command, "version")) {
        say(L("%s runs %s", "%s corre a versão %s"), my_name(), sys->version ? sys->version : "?");
    } else if (!strcmp(command, "help") || !strcmp(command, "start")) {
        say_help();
    } else if (!strcmp(command, "pause")) {
        sys->mining_paused = true;
        say(L("⏸ %s: mining is paused. /resume %s starts it again.", "⏸ %s: mineração em pausa. /retomar %s volta a ligá-la."), my_name(), my_name());
    } else if (!strcmp(command, "resume")) {
        sys->mining_paused = false;
        say(L("▶ %s: mining again.", "▶ %s: a minerar outra vez."), my_name());
    } else if (!strcmp(command, "restart")) {
        say(L("🔄 %s: restarting now.", "🔄 %s: a reiniciar agora."), my_name());
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
    // Anything else is left alone: the chat may have other bots and commands
}

// ---------------------------------------------------------------------------
// Asking Telegram for the newest message
// ---------------------------------------------------------------------------

// The newest update, or NULL. offset=-1 asks for the last one only and leaves
// it there for the other miners. The connection is closed again right away:
// keeping it open costs internal memory that answering needs.
static cJSON * newest_update(const char * token, int * status)
{
    *status = 0;
    char url[192];
    snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/getUpdates?offset=-1&limit=1&timeout=0", token);
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = on_http,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return NULL;

    response_len = 0;
    response[0] = '\0';
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) *status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK || *status != 200) {
        ESP_LOGW(TAG, "Telegram didn't answer the question for new messages (%s, HTTP %d)", esp_err_to_name(err), *status);
        return NULL;
    }
    return cJSON_Parse(response);
}

static bool from_my_chat(const cJSON * message, const char * chat)
{
    const cJSON * from = cJSON_GetObjectItem(message, "chat");
    const cJSON * id = cJSON_GetObjectItem(from, "id");
    const cJSON * username = cJSON_GetObjectItem(from, "username");
    char text[32];
    if (cJSON_IsNumber(id)) {
        snprintf(text, sizeof(text), "%.0f", id->valuedouble);
        if (strcmp(text, chat) == 0) return true;
    }
    return chat[0] == '@' && cJSON_IsString(username) && strcasecmp(username->valuestring, chat + 1) == 0;
}

static void telegram_task(void * arg)
{
    double last_id = -1;
    int registered = -1;    // the language the command list was last sent in

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS + esp_random() % 5000));

        char token[96], chat[32];
        lottup_alerts_get_telegram_token(token, sizeof(token));
        lottup_alerts_get_telegram_chat(chat, sizeof(chat));
        if (!lottup_config_get_bool(LOTTUP_KEY_TG_COMMANDS, false) || !token[0] || !chat[0]
            || !GLOBAL_STATE->SYSTEM_MODULE.is_connected) {
            continue;
        }

        int status;
        cJSON * root = newest_update(token, &status);
        if (!root) {
            vTaskDelay(pdMS_TO_TICKS(BACK_OFF_MS));
            continue;
        }

        const cJSON * update = cJSON_GetArrayItem(cJSON_GetObjectItem(root, "result"), 0);
        const cJSON * id = cJSON_GetObjectItem(update, "update_id");
        if (cJSON_IsNumber(id) && id->valuedouble != last_id) {
            last_id = id->valuedouble;
            // A group or private chat sends "message", a channel "channel_post"
            const cJSON * message = cJSON_GetObjectItem(update, "message");
            if (!message) message = cJSON_GetObjectItem(update, "channel_post");
            const cJSON * text = cJSON_GetObjectItem(message, "text");
            const cJSON * date = cJSON_GetObjectItem(message, "date");
            // Only what was sent since this miner started and in the last two
            // minutes: a /restart from before the restart must not come back
            time_t now = time(NULL);
            time_t started = now - (time_t) (esp_timer_get_time() / 1000000);
            time_t sent = cJSON_IsNumber(date) ? (time_t) date->valuedouble : 0;
            bool fresh = now > 1600000000 && sent >= started && now - sent <= FRESH_S;
            if (fresh && cJSON_IsString(text) && from_my_chat(message, chat)) {
                const cJSON * from = cJSON_GetObjectItem(message, "from");
                remember(from);
                handle(text->valuestring, from);
            }
        }
        cJSON_Delete(root);

        int language = lottup_alerts_portuguese();
        if (registered != language) {
            if (!list_is_ours(token)) {
                ESP_LOGW(TAG, "This bot has commands of its own, so its list is left alone. Give the miners a bot of their own.");
                registered = language;
            } else if (register_commands()) {
                registered = language;
            }
        }
    }
}

void lottup_telegram_start(GlobalState * global_state)
{
    GLOBAL_STATE = global_state;
    // Internal RAM stack: this task reads settings from flash (NVS)
    if (xTaskCreate(telegram_task, "lottup telegram", 8192, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Error creating Telegram task");
    }
}
