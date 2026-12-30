# SPDX-License-Identifier: Apache-2.0
#
#   cmake -S src -B build && cmake --build build && ctest --test-dir build
#
# For Linux. Needs libusb, librtlsdr, libmosquitto, cJSON, Mbed TLS 3 and libmicrohttpd.
cmake_minimum_required(VERSION 3.16)
project(sdr_meter_reader C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(APP_VERSION "dev" CACHE STRING "Shown on the page and in Home Assistant")
option(SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)
option(SANITIZE_THREADS "Build with the thread sanitizer" OFF)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(LIBS REQUIRED IMPORTED_TARGET libusb-1.0 librtlsdr libmosquitto libcjson libmicrohttpd)

add_compile_options(-Wall -Wextra)
if(SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
if(SANITIZE_THREADS)
  add_compile_options(-fsanitize=thread)
  add_link_options(-fsanitize=thread)
endif()

# The decoders and all else that the ESP32 firmware has, too. See tools/sync_upstream.py.
set(UP upstream)
add_library(decoders STATIC
  ${UP}/components/amr_decoder/src/amr_decoder.c
  ${UP}/components/fsk_decoder/src/fsk.c
  ${UP}/components/fsk_decoder/src/orion.c
  ${UP}/components/fsk_decoder/src/wmbus_radio.c
  ${UP}/components/wmbus/src/formats.c
  ${UP}/components/wmbus/src/wmbus.c
  ${UP}/components/wmbus/src/wmbus_makers.c)
target_include_directories(decoders PUBLIC ${UP}/components/amr_decoder/include ${UP}/components/fsk_decoder/include
                           ${UP}/components/wmbus/include)
target_compile_options(decoders PRIVATE -O3) # runs for every sample
target_link_libraries(decoders PUBLIC m)

add_executable(sdr-meter-reader
  app/airspy.c app/app_config.c app/health.c app/iq_to_real.c app/main.c app/mqtt_ha.c app/rtlsdr.c
  app/storage.c app/web.c
  compat/compat.c compat/httpd.c
  ${UP}/main/capture.c ${UP}/main/history.c ${UP}/main/meters.c ${UP}/main/orion_rx.c
  ${UP}/main/packet_log.c ${UP}/main/packet_rate.c ${UP}/main/quiet.c ${UP}/main/reading.c
  ${UP}/main/tune.c ${UP}/main/tune_plan.c)
target_include_directories(sdr-meter-reader PRIVATE app compat)
# The shared files find their own headers next to them, and the others look here.
target_include_directories(sdr-meter-reader PRIVATE ${UP}/main)
target_compile_definitions(sdr-meter-reader PRIVATE _GNU_SOURCE APP_VERSION="${APP_VERSION}")
target_compile_options(sdr-meter-reader PRIVATE -Werror=format)
set_source_files_properties(${UP}/main/meters.c ${UP}/main/capture.c ${UP}/main/tune.c ${UP}/main/orion_rx.c
                            PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")
set_source_files_properties(app/iq_to_real.c PROPERTIES COMPILE_OPTIONS -O3) # runs for every sample
# The shared code plans the tuning with the bandwidth in the settings, which is that of the Airspy.
set_property(SOURCE ${UP}/main/tune.c APPEND PROPERTY COMPILE_OPTIONS
             -include ${CMAKE_CURRENT_SOURCE_DIR}/app/tune_bandwidth.h)
target_link_libraries(sdr-meter-reader PRIVATE decoders PkgConfig::LIBS mbedx509 mbedcrypto Threads::Threads)
# Threads get 128 KB on Alpine unless the program says otherwise.
target_link_options(sdr-meter-reader PRIVATE -Wl,-z,stack-size=1048576)
install(TARGETS sdr-meter-reader RUNTIME DESTINATION bin)

# The folder with the tests is not there when only the app is built.
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../test)
  return()
endif()
enable_testing()
foreach(name decoder fsk settings wmbus)
  add_executable(test_${name} EXCLUDE_FROM_ALL ${UP}/test/host/test_${name}.c)
  target_compile_options(test_${name} PRIVATE -UNDEBUG)
  target_include_directories(test_${name} PRIVATE ${UP}/main)
  target_link_libraries(test_${name} decoders)
  add_test(NAME ${name} COMMAND test_${name})
endforeach()
target_sources(test_settings PRIVATE ${UP}/main/address.c ${UP}/main/history.c ${UP}/main/names.c ${UP}/main/packet_log.c
               ${UP}/main/packet_rate.c ${UP}/main/quiet.c ${UP}/main/reading.c ${UP}/main/tune_plan.c)
target_sources(test_wmbus PRIVATE ${UP}/test/host/aes.c)
add_executable(test_iq_to_real EXCLUDE_FROM_ALL ../test/test_iq_to_real.c app/iq_to_real.c)
target_compile_options(test_iq_to_real PRIVATE -UNDEBUG)
target_link_libraries(test_iq_to_real m)
add_test(NAME iq_to_real COMMAND test_iq_to_real)
# Only test_app.py needs these two.
add_library(fake_rtlsdr SHARED EXCLUDE_FROM_ALL ../test/fake_rtlsdr.c)
target_compile_definitions(fake_rtlsdr PRIVATE _GNU_SOURCE)
set_target_properties(fake_rtlsdr PROPERTIES OUTPUT_NAME rtlsdr SOVERSION 0 LIBRARY_OUTPUT_DIRECTORY fake)
add_executable(make_signal EXCLUDE_FROM_ALL ../test/make_signal.c ${UP}/test/host/aes.c)
target_compile_options(make_signal PRIVATE -Wno-unused-function)
target_link_libraries(make_signal decoders)
add_custom_target(tests DEPENDS test_decoder test_fsk test_settings test_wmbus test_iq_to_real fake_rtlsdr make_signal)
