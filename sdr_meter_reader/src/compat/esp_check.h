/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "esp_err.h"
#include "esp_log.h"

#define ESP_RETURN_ON_FALSE(ok, err, tag, ...) do { \
    if (!(ok)) { \
        ESP_LOGE(tag, __VA_ARGS__); \
        return (err); \
    } \
} while (0)

#define ESP_RETURN_ON_ERROR(x, tag, ...) do { \
    const esp_err_t err_ = (x); \
    if (err_ != ESP_OK) { \
        ESP_LOGE(tag, __VA_ARGS__); \
        return err_; \
    } \
} while (0)
