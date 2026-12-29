/* SPDX-License-Identifier: Apache-2.0
 *
 * Files in the data folder, which Home Assistant keeps and puts in its backups. */
#pragma once
#include <stdbool.h>
#include <stddef.h>

void storage_begin(const char *folder);

/** The whole file with a zero after it, or NULL. The caller frees it. `len` may be NULL. */
char *storage_load(const char *name, size_t *len);
/** Replaces the file in one step, so that a power cut leaves either the old or the new one. */
bool storage_save(const char *name, const void *data, size_t len);
bool storage_remove(const char *name);
/** Renames a file that cannot be used, so that it is not overwritten. */
void storage_set_aside(const char *name);
/** Where a file is. */
void storage_path(const char *name, char *out, size_t size);
