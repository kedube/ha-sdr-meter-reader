/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "esp_err.h"

typedef void (*shutdown_handler_t)(void);

/** Runs before the program ends. The latest one goes first. */
esp_err_t esp_register_shutdown_handler(shutdown_handler_t handler);

/** Ends the program in an orderly way. The service manager starts it again. */
void esp_restart(void) __attribute__((noreturn));

/** Waits until somebody wants the program to end, and runs the shutdown handlers. Before any
 *  thread is started, compat_block_signals() must have been called. */
void compat_block_signals(void);
void compat_wait_for_end(void);
