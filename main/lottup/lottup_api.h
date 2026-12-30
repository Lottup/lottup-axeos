#ifndef LOTTUP_API_H_
#define LOTTUP_API_H_

#include <stdbool.h>
#include <esp_http_server.h>
#include "cJSON.h"

// Lottup AxeOS REST endpoints under /api/lottup/.
void lottup_api_register(httpd_handle_t server, void * user_ctx);

// Sends 403 and returns true when the request touches protected settings
// while the password lock is closed. Handlers return ESP_OK right after.
bool lottup_api_reject_if_locked(httpd_req_t * req);

// True when a settings PATCH body touches pool or stratum (payout) settings.
bool lottup_api_touches_payout(const cJSON * root);

// Every setting the backup knows about, for the diary to see what changed.
cJSON * lottup_api_settings_snapshot(void);

#endif /* LOTTUP_API_H_ */
