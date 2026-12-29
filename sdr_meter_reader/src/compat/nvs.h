/* SPDX-License-Identifier: Apache-2.0
 *
 * Each blob is a file in the data folder, see storage.h. */
#pragma once
#include <stddef.h>
#include "esp_err.h"

#define ESP_ERR_NVS_NOT_FOUND 0x1102
#define ESP_ERR_NVS_INVALID_LENGTH 0x110c

typedef int nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *out);
/** With `out` NULL, only tells the length. */
esp_err_t nvs_get_blob(nvs_handle_t nvs, const char *key, void *out, size_t *len);
esp_err_t nvs_set_blob(nvs_handle_t nvs, const char *key, const void *data, size_t len);
esp_err_t nvs_erase_key(nvs_handle_t nvs, const char *key);
esp_err_t nvs_commit(nvs_handle_t nvs);
void nvs_close(nvs_handle_t nvs);
