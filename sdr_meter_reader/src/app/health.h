/* SPDX-License-Identifier: Apache-2.0
 *
 * What the user should know, for the web page and Home Assistant. */
#pragma once
#include "cJSON.h"

/** One per line, or empty. The caller has to free it. NULL if out of memory. */
char *health_details(void);

/** The same for the web page. */
cJSON *health_json(void);
