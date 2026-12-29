/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdio.h>
#include <stdlib.h>

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105

const char *esp_err_to_name(esp_err_t err);

#define ESP_ERROR_CHECK_WITHOUT_ABORT(x) ({ \
    const esp_err_t err_ = (x); \
    if (err_ != ESP_OK) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, esp_err_to_name(err_)); \
    } \
    err_; \
})
#define ESP_ERROR_CHECK(x) do { \
    if (ESP_ERROR_CHECK_WITHOUT_ABORT(x) != ESP_OK) { \
        exit(1); \
    } \
} while (0)
