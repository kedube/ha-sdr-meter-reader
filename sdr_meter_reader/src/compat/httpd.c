/* SPDX-License-Identifier: Apache-2.0
 *
 * The web server of ESP-IDF as far as it is needed, made with libmicrohttpd. */
#include <arpa/inet.h>
#include <microhttpd.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "web";

#define HEADERS 8
#define TIMEOUT_S 60

struct httpd_reply {
    struct MHD_Connection *connection;
    char *query;
    char *body;
    size_t len;
    bool begun, too_large, sent;
    unsigned status;
    const char *type;
    struct { const char *name, *value; } header[HEADERS];
    int headers;
};

static struct {
    in_addr_t allowed;
    size_t max_body;
    esp_err_t (*handler)(httpd_req_t *req);
} s_server;

/* ------------------------------------------------------------------- replies */

esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *status)
{
    req->reply->status = (unsigned)atoi(status);
    return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type)
{
    req->reply->type = type;
    return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t *req, const char *name, const char *value)
{
    struct httpd_reply *r = req->reply;
    if (r->headers == HEADERS) {
        return ESP_ERR_NO_MEM;
    }
    r->header[r->headers].name = name;
    r->header[r->headers++].value = value;
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *req, const char *data, size_t len)
{
    struct httpd_reply *r = req->reply;
    if (r->sent) {
        return ESP_FAIL;
    }
    struct MHD_Response *response = MHD_create_response_from_buffer(len, (void *)data, MHD_RESPMEM_MUST_COPY);
    if (!response) {
        return ESP_ERR_NO_MEM;
    }
    MHD_add_response_header(response, "Content-Type", r->type);
    MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");
    for (int i = 0; i < r->headers; i++) {
        MHD_add_response_header(response, r->header[i].name, r->header[i].value);
    }
    r->sent = MHD_queue_response(r->connection, r->status, response) == MHD_YES;
    MHD_destroy_response(response); /* it stays until it is sent */
    return r->sent ? ESP_OK : ESP_FAIL;
}

esp_err_t httpd_resp_sendstr(httpd_req_t *req, const char *text)
{
    return httpd_resp_send(req, text, strlen(text));
}

esp_err_t httpd_resp_send_500(httpd_req_t *req)
{
    httpd_resp_set_status(req, "500");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, "Internal error");
}

/* ------------------------------------------------------------------ requests */

static esp_err_t copy(const char *text, size_t len, char *out, size_t size)
{
    if (len >= size) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(out, text, len);
    out[len] = 0;
    return ESP_OK;
}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name, char *out, size_t size)
{
    const char *value = MHD_lookup_connection_value(req->reply->connection, MHD_HEADER_KIND, name);
    return value ? copy(value, strlen(value), out, size) : ESP_ERR_NOT_FOUND;
}

esp_err_t httpd_req_get_url_query_str(httpd_req_t *req, char *out, size_t size)
{
    const char *query = req->reply->query;
    return query ? copy(query, strlen(query), out, size) : ESP_ERR_NOT_FOUND;
}

esp_err_t httpd_query_key_value(const char *query, const char *key, char *out, size_t size)
{
    const size_t n = strlen(key);
    for (const char *p = query; *p; p += strcspn(p, "&"), p += *p == '&') {
        if (!strncmp(p, key, n) && p[n] == '=') {
            return copy(p + n + 1, strcspn(p + n + 1, "&"), out, size);
        }
    }
    return ESP_ERR_NOT_FOUND;
}

/* -------------------------------------------------------------------- server */

static enum MHD_Result check_address(void *cls, const struct sockaddr *address, socklen_t len)
{
    (void)cls;
    (void)len;
    if (address->sa_family != AF_INET) {
        return MHD_NO;
    }
    const in_addr_t from = ((const struct sockaddr_in *)address)->sin_addr.s_addr;
    return from == s_server.allowed || from == htonl(INADDR_LOOPBACK) ? MHD_YES : MHD_NO;
}

/* Comes first for each request. What it returns is `*state` below. */
static void *begin(void *cls, const char *uri, struct MHD_Connection *connection)
{
    (void)cls;
    struct httpd_reply *r = calloc(1, sizeof(*r));
    const char *query = strchr(uri, '?');
    if (r) {
        r->connection = connection;
        r->query = query ? strdup(query + 1) : NULL;
        r->status = MHD_HTTP_OK;
        r->type = "text/plain; charset=utf-8";
    }
    return r;
}

static void end(void *cls, struct MHD_Connection *connection, void **state, enum MHD_RequestTerminationCode why)
{
    (void)cls;
    (void)connection;
    (void)why;
    struct httpd_reply *r = *state;
    if (r) {
        free(r->query);
        free(r->body);
        free(r);
    }
    *state = NULL;
}

static bool add_body(struct httpd_reply *r, const char *data, size_t len)
{
    if (r->len + len > s_server.max_body) {
        r->too_large = true; /* the rest still has to be read before a reply can be sent */
        return true;
    }
    char *body = realloc(r->body, r->len + len + 1);
    if (!body) {
        return false;
    }
    memcpy(body + r->len, data, len);
    r->body = body;
    r->len += len;
    body[r->len] = 0;
    return true;
}

/* Called when the headers are there, for each piece of the body, and at its end. */
static enum MHD_Result on_request(void *cls, struct MHD_Connection *connection, const char *uri, const char *method,
                                  const char *version, const char *data, size_t *len, void **state)
{
    (void)cls;
    (void)connection;
    (void)version;
    struct httpd_reply *r = *state;
    if (!r) {
        return MHD_NO;
    }
    if (!r->begun) {
        r->begun = true;
        return MHD_YES;
    }
    if (*len) {
        const bool ok = r->too_large || add_body(r, data, *len);
        *len = 0;
        return ok ? MHD_YES : MHD_NO;
    }
    httpd_req_t req = { .uri = uri, .body = r->body ? r->body : "", .content_len = r->len, .reply = r };
    if (r->too_large) {
        httpd_resp_set_status(&req, "413 Content Too Large");
        httpd_resp_sendstr(&req, "The request is too large");
    } else if (!strcmp(method, "GET") || !strcmp(method, "POST")) {
        req.method = method[0] == 'G' ? HTTP_GET : HTTP_POST;
        s_server.handler(&req);
    } else {
        httpd_resp_set_status(&req, "405 Method Not Allowed");
        httpd_resp_sendstr(&req, "Not allowed");
    }
    return r->sent ? MHD_YES : MHD_NO;
}

esp_err_t httpd_serve(uint16_t port, const char *allowed, size_t max_body, esp_err_t (*handler)(httpd_req_t *req))
{
    s_server.max_body = max_body;
    s_server.handler = handler;
    s_server.allowed = allowed ? inet_addr(allowed) : htonl(INADDR_LOOPBACK);
    if (s_server.allowed == INADDR_NONE) {
        ESP_LOGE(TAG, "%s is not an IPv4 address", allowed);
        return ESP_ERR_INVALID_ARG;
    }
    if (!MHD_start_daemon(MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_AUTO, port, check_address, NULL, on_request, NULL,
                          MHD_OPTION_URI_LOG_CALLBACK, begin, NULL, MHD_OPTION_NOTIFY_COMPLETED, end, NULL,
                          MHD_OPTION_CONNECTION_TIMEOUT, (unsigned)TIMEOUT_S,
                          MHD_OPTION_LISTENING_ADDRESS_REUSE, 1u, MHD_OPTION_END)) {
        ESP_LOGE(TAG, "port %u cannot be used", port);
        return ESP_FAIL;
    }
    return ESP_OK;
}
