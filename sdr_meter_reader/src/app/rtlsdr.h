/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdint.h>
#include "receiver.h"

/** How much an RTL-SDR receives at once, in Hz. */
#define RTLSDR_BANDWIDTH 2400000u

/** From finding an RTL-SDR to losing it. */
result_t rtlsdr_session(void);
