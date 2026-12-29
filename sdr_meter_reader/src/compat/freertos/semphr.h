/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "queue.h"

typedef QueueHandle_t SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
#define xSemaphoreTake(s, wait) xQueueReceive(s, NULL, wait)
#define xSemaphoreGive(s) xQueueSend(s, NULL, 0)
