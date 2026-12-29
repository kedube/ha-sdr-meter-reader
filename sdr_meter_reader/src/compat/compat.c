/* SPDX-License-Identifier: Apache-2.0
 *
 * The parts of ESP-IDF and FreeRTOS that ../upstream uses, for Linux. See README.md. */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "storage.h"

/* ------------------------------------------------------------ errors and log */

const char *esp_err_to_name(esp_err_t err)
{
    switch (err) {
    case ESP_OK:
        return "OK";
    case ESP_ERR_NO_MEM:
        return "out of memory";
    case ESP_ERR_INVALID_ARG:
        return "invalid argument";
    case ESP_ERR_INVALID_SIZE:
        return "invalid size";
    case ESP_ERR_NOT_FOUND:
    case ESP_ERR_NVS_NOT_FOUND:
        return "not found";
    default:
        return "failed";
    }
}

void compat_log(const char *level, const char *tag, const char *format, ...)
{
    char clock[16], text[512];
    const time_t now = time(NULL);
    struct tm tm;
    strftime(clock, sizeof(clock), "%H:%M:%S", localtime_r(&now, &tm));
    va_list ap;
    va_start(ap, format);
    vsnprintf(text, sizeof(text), format, ap);
    va_end(ap);
    printf("[%s] %s: %s: %s\n", clock, level, tag, text); /* in one call, so that lines of threads do not mix */
    fflush(stdout);
}

/* ---------------------------------------------------------------------- time */

static struct timespec after(TickType_t ms)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_sec += ms / 1000;
    t.tv_nsec += (long)(ms % 1000) * 1000000;
    if (t.tv_nsec >= 1000000000) {
        t.tv_sec++;
        t.tv_nsec -= 1000000000;
    }
    return t;
}

static int64_t s_start_us;

static int64_t monotonic_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static void __attribute__((constructor)) remember_start(void)
{
    s_start_us = monotonic_us();
}

int64_t esp_timer_get_time(void)
{
    return monotonic_us() - s_start_us;
}

/* ----------------------------------------------------- queues and semaphores */

/* A semaphore is a queue of items without a size. */
struct compat_queue {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    uint8_t *items;
    size_t item_size, length, count, first;
};

QueueHandle_t xQueueCreateStatic(UBaseType_t length, UBaseType_t item_size, uint8_t *storage, StaticQueue_t *queue)
{
    (void)queue;
    QueueHandle_t q = calloc(1, sizeof(*q));
    if (!q) {
        return NULL;
    }
    pthread_condattr_t monotonic;
    pthread_condattr_init(&monotonic);
    pthread_condattr_setclock(&monotonic, CLOCK_MONOTONIC); /* setting the clock must not end a wait */
    pthread_cond_init(&q->changed, &monotonic);
    pthread_condattr_destroy(&monotonic);
    pthread_mutex_init(&q->lock, NULL);
    q->items = storage;
    q->item_size = item_size;
    q->length = length;
    return q;
}

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size)
{
    uint8_t *storage = item_size ? malloc((size_t)length * item_size) : NULL;
    if (item_size && !storage) {
        return NULL;
    }
    QueueHandle_t q = xQueueCreateStatic(length, item_size, storage, NULL);
    if (!q) {
        free(storage);
    }
    return q;
}

/* Waits while there are `count` items. Call with the lock held. */
static bool wait_while(QueueHandle_t q, size_t count, TickType_t ticks)
{
    const struct timespec end = after(ticks == portMAX_DELAY ? 0 : ticks);
    while (q->count == count) {
        if (!ticks) {
            return false;
        }
        if (ticks == portMAX_DELAY) {
            pthread_cond_wait(&q->changed, &q->lock);
        } else if (pthread_cond_timedwait(&q->changed, &q->lock, &end) == ETIMEDOUT) {
            return q->count != count;
        }
    }
    return true;
}

BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    pthread_mutex_lock(&q->lock);
    const bool ok = wait_while(q, q->length, wait);
    if (ok) {
        if (item && q->item_size) {
            memcpy(q->items + (q->first + q->count) % q->length * q->item_size, item, q->item_size);
        }
        q->count++;
        pthread_cond_broadcast(&q->changed);
    }
    pthread_mutex_unlock(&q->lock);
    return ok ? pdTRUE : pdFALSE;
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    pthread_mutex_lock(&q->lock);
    const bool ok = wait_while(q, 0, wait);
    if (ok) {
        if (item && q->item_size) {
            memcpy(item, q->items + q->first * q->item_size, q->item_size);
        }
        q->first = (q->first + 1) % q->length;
        q->count--;
        pthread_cond_broadcast(&q->changed);
    }
    pthread_mutex_unlock(&q->lock);
    return ok ? pdTRUE : pdFALSE;
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return xQueueCreate(1, 0);
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    SemaphoreHandle_t s = xSemaphoreCreateBinary();
    if (s) {
        xSemaphoreGive(s);
    }
    return s;
}

/* --------------------------------------------------------------------- tasks */

typedef struct {
    void (*run)(void *);
    void *arg;
    char name[16]; /* as many as Linux keeps */
} task_t;

static void *run_task(void *arg)
{
    const task_t task = *(task_t *)arg;
    free(arg);
    pthread_setname_np(pthread_self(), task.name);
    task.run(task.arg);
    return NULL;
}

BaseType_t xTaskCreatePinnedToCore(void (*run)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t priority,
                                   TaskHandle_t *out, BaseType_t core)
{
    (void)stack; /* the linker sets it for all threads, see CMakeLists.txt */
    (void)priority;
    (void)out;
    (void)core;
    task_t *task = malloc(sizeof(*task));
    pthread_t thread;
    if (!task) {
        return pdFALSE;
    }
    *task = (task_t) { .run = run, .arg = arg };
    snprintf(task->name, sizeof(task->name), "%s", name);
    if (pthread_create(&thread, NULL, run_task, task)) {
        free(task);
        return pdFALSE;
    }
    pthread_detach(thread);
    return pdPASS;
}

void vTaskDelete(TaskHandle_t task)
{
    (void)task;
    pthread_exit(NULL);
}

void vTaskDelay(TickType_t ticks)
{
    const struct timespec end = after(ticks);
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &end, NULL) == EINTR) {
    }
}

/* ------------------------------------------------------------ end of the program */

#define HANDLERS 8
static shutdown_handler_t s_handler[HANDLERS];
static int s_handlers;

esp_err_t esp_register_shutdown_handler(shutdown_handler_t handler)
{
    if (s_handlers == HANDLERS) {
        return ESP_ERR_NO_MEM;
    }
    s_handler[s_handlers++] = handler; /* only used while starting */
    return ESP_OK;
}

static sigset_t end_signals(void)
{
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGUSR1); /* esp_restart() */
    return set;
}

void compat_block_signals(void)
{
    const sigset_t set = end_signals();
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    signal(SIGPIPE, SIG_IGN);
}

void compat_wait_for_end(void)
{
    const sigset_t set = end_signals();
    int got = 0;
    while (sigwait(&set, &got)) {
    }
    compat_log("INFO", "main", got == SIGUSR1 ? "restarting" : "stopping");
    while (s_handlers) {
        s_handler[--s_handlers]();
    }
}

void esp_restart(void)
{
    kill(getpid(), SIGUSR1); /* the main thread does it */
    while (true) {
        pause();
    }
}

/* ------------------------------------------------------------------- storage */

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *out)
{
    (void)name;
    (void)mode;
    *out = 1;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t nvs, const char *key, void *out, size_t *len)
{
    (void)nvs;
    size_t size = 0;
    char *data = storage_load(key, &size);
    if (!data) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    esp_err_t err = ESP_OK;
    if (out && *len < size) {
        err = ESP_ERR_NVS_INVALID_LENGTH;
    } else if (out) {
        memcpy(out, data, size);
    }
    *len = size;
    free(data);
    return err;
}

esp_err_t nvs_set_blob(nvs_handle_t nvs, const char *key, const void *data, size_t len)
{
    (void)nvs;
    return storage_save(key, data, len) ? ESP_OK : ESP_FAIL;
}

esp_err_t nvs_erase_key(nvs_handle_t nvs, const char *key)
{
    (void)nvs;
    return storage_remove(key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_commit(nvs_handle_t nvs)
{
    (void)nvs;
    return ESP_OK;
}

void nvs_close(nvs_handle_t nvs)
{
    (void)nvs;
}
