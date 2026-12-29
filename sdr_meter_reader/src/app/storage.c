/* SPDX-License-Identifier: Apache-2.0 */
#include "storage.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"

static const char *TAG = "storage";
#define PATH_SIZE 512

static const char *s_folder = ".";

void storage_begin(const char *folder)
{
    s_folder = folder;
}

void storage_path(const char *name, char *out, size_t size)
{
    snprintf(out, size, "%s/%s", s_folder, name);
}

char *storage_load(const char *name, size_t *len)
{
    char path[PATH_SIZE];
    storage_path(name, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno != ENOENT) {
            ESP_LOGE(TAG, "cannot read %s: %s", path, strerror(errno));
        }
        return NULL;
    }
    struct stat st;
    char *data = !fstat(fileno(f), &st) ? malloc((size_t)st.st_size + 1) : NULL;
    size_t n = data ? fread(data, 1, (size_t)st.st_size, f) : 0;
    fclose(f);
    if (data) {
        data[n] = 0;
    }
    if (len) {
        *len = n;
    }
    return data;
}

static bool write_file(const char *path, const char *data, size_t len)
{
    const int f = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); /* it may have passwords */
    if (f < 0) {
        return false;
    }
    bool ok = true;
    while (ok && len) {
        const ssize_t n = write(f, data, len);
        if (n > 0) {
            data += n;
            len -= (size_t)n;
        } else {
            ok = n < 0 && errno == EINTR;
        }
    }
    ok = ok && !fsync(f);
    return !close(f) && ok;
}

bool storage_save(const char *name, const void *data, size_t len)
{
    char path[PATH_SIZE], fresh[PATH_SIZE + 4];
    storage_path(name, path, sizeof(path));
    snprintf(fresh, sizeof(fresh), "%s.new", path);
    if (write_file(fresh, data, len) && !rename(fresh, path)) {
        const int folder = open(s_folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (folder >= 0) {
            fsync(folder);
            close(folder);
        }
        return true;
    }
    ESP_LOGE(TAG, "cannot write %s: %s", path, strerror(errno));
    unlink(fresh);
    return false;
}

bool storage_remove(const char *name)
{
    char path[PATH_SIZE];
    storage_path(name, path, sizeof(path));
    return !unlink(path);
}

void storage_set_aside(const char *name)
{
    char path[PATH_SIZE], aside[PATH_SIZE + 8];
    storage_path(name, path, sizeof(path));
    snprintf(aside, sizeof(aside), "%s.damaged", path);
    if (!rename(path, aside)) {
        ESP_LOGW(TAG, "kept as %s", aside);
    }
}
