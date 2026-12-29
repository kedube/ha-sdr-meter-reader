/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

/** One line on the standard output, which is the app's log in Home Assistant. */
void compat_log(const char *level, const char *tag, const char *format, ...) __attribute__((format(printf, 3, 4)));

#define ESP_LOGE(tag, ...) compat_log("ERROR", tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) compat_log("WARNING", tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) compat_log("INFO", tag, __VA_ARGS__)
