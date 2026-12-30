/* SPDX-License-Identifier: Apache-2.0
 *
 * Only for upstream/main/tune.c, which stays as it is in the ESP32 firmware: makes it plan
 * with the bandwidth of the radio that is plugged in instead of the one in the settings. */
#pragma once
#include "airspy.h"
#include "tune_plan.h"

#define tune_plan_init(plan, freq_hz, gain, iq_rate, meters, fixed) \
    tune_plan_init(plan, freq_hz, gain, ((void)(iq_rate), airspy_tuning_bandwidth()), meters, fixed)
