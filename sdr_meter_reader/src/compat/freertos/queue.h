/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "FreeRTOS.h"

typedef struct compat_queue *QueueHandle_t;
typedef struct { int unused; } StaticQueue_t;

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size);
QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t item_size, uint8_t *storage, StaticQueue_t *queue);
BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t wait);
