# What the shared code expects from ESP-IDF

`../upstream` is written for an ESP32. This folder has the few functions of ESP-IDF and
FreeRTOS that it uses, made with what Linux has. Only those that are needed are here, and
only as far as they are needed.

| Header | Made with |
| --- | --- |
| `freertos/*.h` | POSIX threads. A tick is a millisecond. Priorities and cores are ignored. |
| `esp_timer.h`, `esp_log.h`, `esp_system.h`, `esp_heap_caps.h` | the C library |
| `nvs.h` | one file for each blob in the data folder |
| `esp_http_server.h` | libmicrohttpd |

`psa/crypto.h` and `cJSON.h` are the real ones, from Mbed TLS and cJSON.
