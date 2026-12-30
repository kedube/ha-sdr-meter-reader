/* SPDX-License-Identifier: Apache-2.0 */
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include "airspy.h"
#include "app_config.h"
#include "esp_log.h"
#include "esp_system.h"
#include "meters.h"
#include "mqtt_ha.h"
#include "orion_rx.h"
#include "storage.h"
#include "web.h"

static app_config_t s_config;

static const char USAGE[] =
    "Usage: sdr-meter-reader [options]\n"
    "  --data FOLDER          where the settings and the history are kept (.)\n"
    "  --page FILE            the web page (index.html)\n"
    "  --port NUMBER          of the web page (8099)\n"
    "  --allow ADDRESS        IPv4 address that may open the web page, besides this computer\n"
    "  --broker-command PATH  prints Home Assistant's MQTT broker\n"
    "  --replay FILE          a recording from an Airspy to use instead of a radio\n";

int main(int argc, char **argv)
{
    const char *data = ".", *page = "index.html", *allowed = NULL, *command = NULL, *replay = NULL;
    int port = 8099;
    static const struct option OPTIONS[] = {
        { "data", required_argument, NULL, 'd' },
        { "page", required_argument, NULL, 'g' },
        { "port", required_argument, NULL, 'p' },
        { "allow", required_argument, NULL, 'a' },
        { "broker-command", required_argument, NULL, 'b' },
        { "replay", required_argument, NULL, 'r' },
        { NULL, 0, NULL, 0 },
    };
    for (int c; (c = getopt_long(argc, argv, "", OPTIONS, NULL)) != -1;) {
        switch (c) {
        case 'd':
            data = optarg;
            break;
        case 'g':
            page = optarg;
            break;
        case 'p':
            port = atoi(optarg);
            break;
        case 'a':
            allowed = optarg;
            break;
        case 'b':
            command = optarg;
            break;
        case 'r':
            replay = optarg;
            break;
        default:
            fputs(USAGE, stderr);
            return 1;
        }
    }
    if (optind < argc || port < 1 || port > 65535) {
        fputs(USAGE, stderr);
        return 1;
    }

    compat_block_signals();
    ESP_LOGI("main", "SDR Meter Reader %s", APP_VERSION);
    storage_begin(data);
    app_config_load(&s_config);

    /* They stop in the opposite order. */
    ESP_ERROR_CHECK(meters_start(&s_config));
    if (s_config.orion && s_config.region == REGION_AMERICA) {
        ESP_ERROR_CHECK(orion_rx_start(meters_on_orion));
    }
    ESP_ERROR_CHECK(airspy_start(&s_config, replay, meters_on_message, meters_on_frame));
    ESP_ERROR_CHECK(web_start(&s_config, page, (uint16_t)port, allowed));
    ESP_ERROR_CHECK(mqtt_ha_start(&s_config, command));
    compat_wait_for_end();
    return 0;
}
