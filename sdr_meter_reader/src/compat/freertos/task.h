/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "FreeRTOS.h"

typedef void *TaskHandle_t;

/** A detached thread. The stack size, priority and core are ignored, and `out` must be NULL. */
BaseType_t xTaskCreatePinnedToCore(void (*run)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t priority,
                                   TaskHandle_t *out, BaseType_t core);
#define xTaskCreate(run, name, stack, arg, priority, out) xTaskCreatePinnedToCore(run, name, stack, arg, priority, out, 0)
/** Only for the calling task: `task` must be NULL. */
void vTaskDelete(TaskHandle_t task) __attribute__((noreturn));
void vTaskDelay(TickType_t ticks);
