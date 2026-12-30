/* SPDX-License-Identifier: Apache-2.0 */
#include "health.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "airspy.h"
#include "meters.h"

#define IDLE_S 300 /* reconnecting the radio takes less */
#define TOO_FEW 95 /* percent of the samples */
#define SIZE 2048

/* Lines that do not fit any more are left out. */
static void __attribute__((format(printf, 2, 3))) add_line(char text[SIZE], const char *format, ...)
{
    const size_t end = strlen(text);
    size_t n = end;
    if (n && n < SIZE - 1) {
        text[n++] = '\n';
    }
    va_list ap;
    va_start(ap, format);
    if (vsnprintf(text + n, SIZE - n, format, ap) >= (int)(SIZE - n)) {
        text[end] = 0;
    }
    va_end(ap);
}

char *health_details(void)
{
    char *text = calloc(1, SIZE);
    meter_silence_t *silent = calloc(MAX_METERS, sizeof(*silent));
    if (!text || !silent) {
        free(text);
        free(silent);
        return NULL;
    }
    airspy_status_t radio;
    airspy_get_status(&radio);
    if (radio.idle_s >= IDLE_S) {
        add_line(text, "The radio is not receiving. %s.", radio.state);
    } else if (radio.silent) {
        add_line(text, "The radio does not hear any meters now. Check the antenna. If that does not help, unplug the "
                 "%s and plug it in again.", radio.device);
    } else {
        if (radio.streaming && radio.rate_percent > 0 && radio.rate_percent < TOO_FEW) {
            add_line(text, "Only %.0f%% of the radio signal arrives, because the computer or its USB ports are too busy.%s",
                     radio.rate_percent, radio.bandwidth > 3000000 ? " Choose 3 MHz bandwidth under Radio, Gain and frequency." : "");
        }
        const int count = meters_silent(silent);
        for (int i = 0; i < count; i++) {
            const unsigned hours = (silent[i].for_s + 1800) / 3600;
            const char *format = silent[i].heard
                                 ? "%s was last heard %u hours ago. Try moving the antenna."
                                 : "%s has not been heard since the app started %u hours ago. Try moving the antenna.";
            add_line(text, format, silent[i].name, hours);
        }
    }
    free(silent);
    return text;
}

cJSON *health_json(void)
{
    char *details = health_details();
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "problem", details ? details : "");
    free(details);
    return o;
}
