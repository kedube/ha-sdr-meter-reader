/* SPDX-License-Identifier: Apache-2.0
 *
 * The functions for request handlers are those of ESP-IDF. Starting the server is not. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum { HTTP_GET, HTTP_POST } httpd_method_t;

/** One request with its reply. All of it has arrived before the handler runs. */
typedef struct httpd_req {
    httpd_method_t method;
    const char *uri;    /**< Without what follows the question mark */
    const char *body;   /**< Ends with a zero that does not count */
    size_t content_len;
    struct httpd_reply *reply; /**< Private */
} httpd_req_t;

esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *status); /* "400 Bad Request" */
esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type);
esp_err_t httpd_resp_set_hdr(httpd_req_t *req, const char *name, const char *value);
esp_err_t httpd_resp_send(httpd_req_t *req, const char *data, size_t len);
esp_err_t httpd_resp_sendstr(httpd_req_t *req, const char *text);
esp_err_t httpd_resp_send_500(httpd_req_t *req);

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name, char *out, size_t size);
/** What follows the question mark. */
esp_err_t httpd_req_get_url_query_str(httpd_req_t *req, char *out, size_t size);
esp_err_t httpd_query_key_value(const char *query, const char *key, char *out, size_t size);

/**
 * Serve HTTP on `port`, with one thread for all requests: a handler never runs twice at
 * the same time. Only this computer and the IPv4 address `allowed` (may be NULL) may
 * connect. The handler has to send a reply.
 */
esp_err_t httpd_serve(uint16_t port, const char *allowed, size_t max_body, esp_err_t (*handler)(httpd_req_t *req));
