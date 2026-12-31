/* SPDX-License-Identifier: Apache-2.0 */
#include "web.h"

#include <math.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "airspy.h"
#include "capture.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "health.h"
#include "meters.h"
#include "mqtt_ha.h"
#include "tune.h"

static const char *TAG = "web";
/* All settings and a certificate. In JSON, a line break takes two characters. */
#define MAX_BODY (16384 + 2 * MAX_CERTIFICATE)
/* The data that the page shows first goes behind this. */
#define FIRST_DATA "<script type=\"application/json\" id=\"first\">"

static app_config_t *s_cfg;
static char *s_page;      /* the web page, up to and with FIRST_DATA */
static char *s_page_rest; /* and after it */
static char s_policy[1024]; /* what it may do */

esp_err_t web_send_json(httpd_req_t *req, cJSON *json)
{
    char *text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!text) {
        return httpd_resp_send_500(req);
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t err = httpd_resp_sendstr(req, text);
    free(text);
    return err;
}

static cJSON *config_json(void)
{
    app_config_lock();
    cJSON *o = app_config_to_json(s_cfg, false);
    app_config_unlock();
    char *ca = app_config_load_ca();
    cJSON_AddStringToObject(o, "mqtt_ca", ca ? ca : ""); /* certificates are not secret */
    free(ca);
    return o;
}

static esp_err_t get_config(httpd_req_t *req)
{
    return web_send_json(req, config_json());
}

static double round_to(double v, double step)
{
    return round(v / step) * step;
}

static cJSON *status_json(void)
{
    airspy_status_t st;
    airspy_get_status(&st);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", APP_VERSION);
    cJSON_AddNumberToObject(o, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(o, "time", (double)time(NULL));

    cJSON_AddBoolToObject(o, "mqtt_connected", mqtt_ha_connected());
    cJSON_AddStringToObject(o, "mqtt_problem", mqtt_ha_problem());
    cJSON_AddItemToObject(o, "mqtt", mqtt_ha_json());

    cJSON *r = cJSON_AddObjectToObject(o, "receiver");
    cJSON_AddStringToObject(r, "state", st.state);
    cJSON_AddBoolToObject(r, "streaming", st.streaming);
    cJSON_AddStringToObject(r, "device", st.device);
    cJSON_AddStringToObject(r, "firmware", st.firmware);
    cJSON_AddNumberToObject(r, "bandwidth", st.bandwidth);
    cJSON_AddNumberToObject(r, "rate_msps", round_to(st.rate_msps, 0.001));
    cJSON_AddNumberToObject(r, "rate_percent", round_to(st.rate_percent, 0.1));
    cJSON_AddNumberToObject(r, "dsp_load", round_to(st.dsp_load, 0.1));
    cJSON_AddNumberToObject(r, "level_dbfs", round_to(st.decoder.level_dbfs, 0.1));
    cJSON_AddNumberToObject(r, "clip_percent", round_to(st.decoder.clip_percent, 0.01));
    cJSON_AddNumberToObject(r, "candidates", st.decoder.candidates);
    cJSON_AddNumberToObject(r, "restarts", st.restarts);
    cJSON *m = cJSON_AddObjectToObject(r, "messages");
    uint8_t types[PACKET_TYPES];
    const int count = airspy_packet_types(types);
    for (int i = 0; i < count; i++) {
        cJSON_AddNumberToObject(m, packet_name(types[i]), st.decoder.messages[types[i]]);
    }
    cJSON_AddItemToObject(o, "system", health_json());
    cJSON_AddItemToObject(o, "heard", meters_heard_json());
    cJSON_AddItemToObject(o, "tuning", tune_json());
    cJSON_AddBoolToObject(o, "capturing", capture_is_on());
    return o;
}

static esp_err_t get_status(httpd_req_t *req)
{
    return web_send_json(req, status_json());
}

static esp_err_t get_history(httpd_req_t *req)
{
    return web_send_json(req, meters_history_json());
}

static esp_err_t get_packets(httpd_req_t *req)
{
    return web_send_json(req, meters_packets_json());
}

esp_err_t web_fail(httpd_req_t *req, const char *message)
{
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, message);
}

static void restart_later(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500)); /* let the reply and MQTT messages out */
    esp_restart();
}

void web_restart(void)
{
    if (xTaskCreate(restart_later, "restart", 0, NULL, 0, NULL) != pdPASS) {
        esp_restart();
    }
}

/* Browsers refuse to send this content type across origins without a preflight,
 * which is never answered: other web pages cannot get in. */
static bool is_json(httpd_req_t *req)
{
    char type[40] = "";
    httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type));
    return !strncmp(type, "application/json", 16);
}

/* Reads and parses the request body. Replies and returns NULL if it is not usable. */
static cJSON *read_json(httpd_req_t *req)
{
    if (!is_json(req)) {
        web_fail(req, "Expected application/json");
        return NULL;
    }
    cJSON *json = cJSON_Parse(req->body);
    if (!cJSON_IsObject(json)) {
        cJSON_Delete(json);
        web_fail(req, "Not valid JSON");
        return NULL;
    }
    return json;
}

static const char *text_of(const cJSON *json, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(json, key);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

/* `problem`: what went wrong, or NULL. */
static esp_err_t answer(httpd_req_t *req, const char *problem)
{
    return problem ? web_fail(req, problem) : httpd_resp_sendstr(req, "OK");
}

/* For what can be started and stopped: the request is {} or { "stop": true }. */
static esp_err_t start_or_stop(httpd_req_t *req, const char *(*start)(void), void (*stop)(void))
{
    cJSON *json = read_json(req);
    if (!json) {
        return ESP_OK;
    }
    const char *problem = NULL;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "stop"))) {
        stop();
    } else {
        problem = start();
    }
    cJSON_Delete(json);
    return answer(req, problem);
}

/* --------------------------------------------------------------- settings */

static esp_err_t post_restart(httpd_req_t *req)
{
    if (!is_json(req)) {
        return web_fail(req, "Expected application/json");
    }
    ESP_LOGI(TAG, "restarting, asked for on the page");
    esp_err_t err = answer(req, NULL);
    web_restart();
    return err;
}

static const char *check_certificate(const char *pem)
{
    if (strlen(pem) > MAX_CERTIFICATE) {
        return "The certificate is too long. Only the one that signed the broker's certificate is needed.";
    }
    return pem[0] ? mqtt_ha_check_certificate(pem) : NULL;
}

static const char *tune(void)
{
    return tune_start(s_cfg);
}

static esp_err_t post_tune(httpd_req_t *req)
{
    return start_or_stop(req, tune, tune_stop);
}

static esp_err_t post_capture(httpd_req_t *req)
{
    return start_or_stop(req, capture_start, capture_stop);
}

/* The saved MQTT password counts as "unchanged" only for the broker and user it was
 * entered for. Otherwise, whoever can open the page could have it sent to a broker of
 * their own. Returns what is wrong, or NULL. */
static const char *check_mqtt_password(const app_config_t *saved, const char *uri, const char *user)
{
    return user[0] && saved->mqtt_pass[0] && (strcmp(uri, saved->mqtt_uri) || strcmp(user, saved->mqtt_user))
           ? "Enter the MQTT password again, because the address or user name changed." : NULL;
}

static esp_err_t post_mqtt_test(httpd_req_t *req)
{
    cJSON *json = read_json(req);
    if (!json) {
        return ESP_OK;
    }
    const char *uri = text_of(json, "mqtt_uri"), *user = text_of(json, "mqtt_user"), *pass = text_of(json, "mqtt_pass");
    char saved[sizeof(s_cfg->mqtt_pass)] = "";
    const char *problem = NULL;
    app_config_lock();
    if (!pass && uri && user) {
        problem = check_mqtt_password(s_cfg, uri, user);
        if (!problem && user[0]) {
            strcpy(saved, s_cfg->mqtt_pass);
        }
        pass = saved;
    }
    app_config_unlock();
    if (!uri || !user || (strncmp(uri, "mqtt://", 7) && strncmp(uri, "mqtts://", 8))) {
        problem = "Enter the broker's address first.";
    }
    const char *certificate = text_of(json, "mqtt_ca");
    char *saved_certificate = certificate ? NULL : app_config_load_ca();
    if (!problem && certificate) {
        problem = check_certificate(certificate);
    }
    if (!problem) {
        problem = mqtt_ha_test(uri, user, pass, certificate ? certificate : saved_certificate);
    }
    free(saved_certificate);
    cJSON_Delete(json);
    return answer(req, problem);
}

/* `next` already has what is in `json`. Returns what is wrong, or NULL. */
static const char *check_passwords(const cJSON *json, app_config_t *next)
{
    if (text_of(json, "mqtt_pass")) {
        return NULL;
    }
    if (!next->mqtt_user[0]) {
        next->mqtt_pass[0] = 0; /* it belonged to a user name */
    }
    return check_mqtt_password(s_cfg, next->mqtt_uri, next->mqtt_user);
}

/* Stores the certificate if it is another one. Returns what is wrong, or NULL. */
static const char *change_certificate(const cJSON *json, bool *changed)
{
    const char *pem = text_of(json, "mqtt_ca");
    if (!pem) {
        return NULL;
    }
    char *old = app_config_load_ca();
    *changed = strcmp(pem, old ? old : "") != 0;
    free(old);
    const char *problem = *changed ? check_certificate(pem) : NULL;
    if (*changed && !problem && app_config_save_ca(pem) != ESP_OK) {
        problem = "Could not save. Is the disk full?";
    }
    return problem;
}

static esp_err_t post_config(httpd_req_t *req)
{
    cJSON *json = read_json(req);
    if (!json) {
        return ESP_OK;
    }
    tune_stop(); /* it changes the settings, too, and counts on the meters staying the same */
    app_config_t *next = malloc(sizeof(*next));
    const char *problem = "Out of memory";
    bool restart = false, new_certificate = false;

    app_config_edit_begin();
    if (next) {
        *next = *s_cfg;
        if (app_config_from_json(next, json, &problem) && !(problem = check_passwords(json, next)) &&
                !(problem = change_certificate(json, &new_certificate))) {
            problem = app_config_save(next) == ESP_OK ? NULL : "Could not save. Is the disk full?";
        }
    }
    if (!problem) {
        restart = new_certificate || app_config_needs_restart(s_cfg, next);
        mqtt_ha_forget_removed(next);
        if (!restart) {
            app_config_lock();
            *s_cfg = *next;
            app_config_unlock();
            meters_config_changed();
            mqtt_ha_meters_changed();
            airspy_retune(next);
        }
    }
    if (!restart) { /* otherwise nothing else may be saved anymore */
        app_config_edit_end();
    }
    free(next);
    cJSON_Delete(json);
    if (problem) {
        return web_fail(req, problem);
    }
    ESP_LOGI(TAG, "settings saved%s", restart ? ", restarting" : "");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "restart", restart);
    esp_err_t err = web_send_json(req, o);
    if (restart) {
        web_restart();
    }
    return err;
}

/* ----------------------------------------------------------------- server */

/* What the page shows first is already in it. Home Assistant shows the page as soon as it has
 * loaded, and it would be empty until its own requests are answered. */
static esp_err_t get_index(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "config", config_json());
    cJSON_AddItemToObject(o, "status", status_json());
    cJSON_AddItemToObject(o, "history", meters_history_json());
    char *first = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    size_t tags = 0;
    for (const char *at = first; at && (at = strchr(at, '<')); at++) {
        tags++;
    }
    const size_t len = strlen(s_page), rest = strlen(s_page_rest);
    char *page = first ? malloc(len + strlen(first) + 5 * tags + rest + 1) : NULL;
    if (!page) {
        free(first);
        return httpd_resp_send_500(req);
    }
    memcpy(page, s_page, len);
    char *to = page + len;
    for (const char *from = first; *from; from++) {
        if (*from == '<') { /* the name of a meter cannot end the script */
            memcpy(to, "\\u003c", 6);
            to += 6;
        } else {
            *to++ = *from;
        }
    }
    memcpy(to, s_page_rest, rest + 1);
    free(first);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Content-Security-Policy", s_policy);
    const esp_err_t err = httpd_resp_sendstr(req, page);
    free(page);
    return err;
}

typedef struct {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *req);
} route_t;

static const route_t ROUTES[] = {
    { "/", HTTP_GET, get_index },
    { "/api/status", HTTP_GET, get_status },
    { "/api/history", HTTP_GET, get_history },
    { "/api/packets", HTTP_GET, get_packets },
    { "/api/config", HTTP_GET, get_config },
    { "/api/config", HTTP_POST, post_config },
    { "/api/mqtt/test", HTTP_POST, post_mqtt_test },
    { "/api/tune", HTTP_POST, post_tune },
    { "/api/capture", HTTP_GET, capture_get },
    { "/api/capture", HTTP_POST, post_capture },
    { "/api/capture/signal", HTTP_GET, capture_get_signal },
    { "/api/restart", HTTP_POST, post_restart },
};

static esp_err_t serve(httpd_req_t *req)
{
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        if (ROUTES[i].method == req->method && !strcmp(ROUTES[i].uri, req->uri)) {
            return ROUTES[i].handler(req);
        }
    }
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_sendstr(req, "Not found");
}

static char *load_page(const char *file)
{
    FILE *f = fopen(file, "rb");
    char *page = NULL;
    if (f && !fseek(f, 0, SEEK_END)) {
        const long size = ftell(f);
        rewind(f);
        page = size > 0 ? calloc(1, (size_t)size + 1) : NULL;
        if (page && fread(page, 1, (size_t)size, f) != (size_t)size) {
            free(page);
            page = NULL;
        }
    }
    if (f) {
        fclose(f);
    }
    return page;
}

/* Only the scripts that are in the page now may run, so that nothing that comes in by radio
 * can ever become one. */
static bool make_policy(void)
{
    char scripts[512] = "";
    size_t used = 0;
    for (const char *at = s_page; (at = strstr(at, "<script>"));) {
        const char *start = at + 8, *end = strstr(start, "</script>");
        unsigned char hash[32], text[64];
        size_t len;
        if (!end || mbedtls_sha256((const unsigned char *)start, (size_t)(end - start), hash, 0) ||
                mbedtls_base64_encode(text, sizeof(text), &len, hash, sizeof(hash))) {
            return false;
        }
        used += (size_t)snprintf(scripts + used, sizeof(scripts) - used, " 'sha256-%s'", text);
        if (used >= sizeof(scripts)) {
            return false;
        }
        at = end;
    }
    return snprintf(s_policy, sizeof(s_policy),
                    "default-src 'none'; style-src 'unsafe-inline'; script-src%s; img-src data:; connect-src 'self'; "
                    "base-uri 'none'; form-action 'none'; frame-ancestors 'self'", scripts) < (int)sizeof(s_policy);
}

esp_err_t web_start(app_config_t *cfg, const char *page, uint16_t port, const char *allowed)
{
    s_cfg = cfg;
    s_page = load_page(page);
    char *first = s_page && make_policy() ? strstr(s_page, FIRST_DATA) : NULL;
    ESP_RETURN_ON_FALSE(first, ESP_FAIL, TAG, "%s cannot be used", page);
    first += strlen(FIRST_DATA);
    s_page_rest = strdup(first);
    *first = 0;
    ESP_RETURN_ON_FALSE(s_page_rest, ESP_ERR_NO_MEM, TAG, "no memory for the page");
    return httpd_serve(port, allowed, MAX_BODY, serve);
}
