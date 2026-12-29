/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "app_config.h"
#include "cJSON.h"
#include "esp_err.h"
#include "esp_http_server.h"

/**
 * Serve the web page from the file `page`, and what it needs. There is no login: only
 * `allowed` may connect, which is where Home Assistant's requests come from. Home Assistant
 * has checked by then who it is.
 */
esp_err_t web_start(app_config_t *cfg, const char *page, uint16_t port, const char *allowed);

/* For request handlers in other files. */
esp_err_t web_send_json(httpd_req_t *req, cJSON *json); /* deletes `json` */
esp_err_t web_fail(httpd_req_t *req, const char *message);

/** Restart in a moment, once the reply is out. */
void web_restart(void);
