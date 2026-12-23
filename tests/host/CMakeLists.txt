cmake_minimum_required(VERSION 3.16)
project(molt_host_tests LANGUAGES CXX C)

# Compiled from ESP-IDF's own tree rather than vendored: a second copy would
# drift from the one the firmware links, and a parser tested against a
# different cJSON than it ships with is a parser that has not been tested.
#
# Walked up to rather than counted to, because this repository is also cloned
# standalone and checked out into worktrees, which sit at different depths.
# $IDF_PATH is tried first so CI, which exports it, needs no probing at all.
set(CJSON_DIR "")
if(DEFINED ENV{IDF_PATH} AND EXISTS $ENV{IDF_PATH}/components/json/cJSON/cJSON.c)
    set(CJSON_DIR $ENV{IDF_PATH}/components/json/cJSON)
else()
    # One declaration of the required version (this repo's own .idf-version),
    # rather than a glob that would silently pick whichever checkout it found
    # first among possibly several versioned .tools/esp-idf-* directories.
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/../../.idf-version _idf_version LIMIT_COUNT 1)
    set(_probe ${CMAKE_CURRENT_SOURCE_DIR})
    foreach(_level RANGE 8)
        if(EXISTS ${_probe}/.tools/esp-idf-${_idf_version}/components/json/cJSON/cJSON.c)
            set(CJSON_DIR ${_probe}/.tools/esp-idf-${_idf_version}/components/json/cJSON)
            break()
        endif()
        get_filename_component(_probe ${_probe} DIRECTORY)
    endforeach()
endif()
if(CJSON_DIR STREQUAL "")
    message(FATAL_ERROR
        "cJSON not found, so the manifest parser cannot be built or tested.\n"
        "Fix by either:\n"
        "  . /path/to/esp-idf/export.sh      # exports IDF_PATH; tried first\n"
        "  ./scripts/bootstrap-idf.sh        # installs into this repo's .tools/\n")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Molt's pure units compile on the host with no ESP-IDF at all. Anything that
# needs esp_ota_ops or esp_http_client is not in this list: device_tests, below,
# has those.
add_executable(host_tests
    test_main.cpp
    test_ota_pure.cpp
    test_ota_quiesce.cpp
    test_ota_layout.cpp
    test_ota_http.cpp
    test_ota_manifest.cpp
    test_ota_push.cpp
    test_logring.cpp
    test_molt_namespace.cpp
    ../../src/logring.c
    ../../src/ota_version.cpp
    ../../src/ota_image.cpp
    ../../src/ota_prefix.cpp
    ../../src/ota_quiesce.cpp
    ../../src/ota_http.cpp
    ../../src/ota_source_manifest.cpp
    ${CJSON_DIR}/cJSON.c
)
target_include_directories(host_tests PRIVATE ../../include ${CJSON_DIR})
target_compile_definitions(host_tests PRIVATE MOLT_HOST_BUILD)

# BorrowLink's run.sh sets -Wall -Wextra -Werror and it is the workspace's
# precedent for a shared library, so Molt matches it. Scoped per source rather
# than per target, because Task 4 adds ESP-IDF's cJSON to this executable and
# third-party C under -Werror fails on warnings nobody here can fix.
set(MOLT_STRICT -Wall -Wextra -Werror)
set_source_files_properties(
    test_main.cpp test_ota_pure.cpp test_ota_quiesce.cpp test_ota_layout.cpp
    test_ota_push.cpp test_logring.cpp test_molt_namespace.cpp
    ../../src/ota_version.cpp ../../src/ota_image.cpp
    ../../src/ota_prefix.cpp ../../src/ota_quiesce.cpp ../../src/logring.c
    PROPERTIES COMPILE_OPTIONS "${MOLT_STRICT}")

# This task's four files join the strict list. ${CJSON_DIR}/cJSON.c does not:
# it is ESP-IDF's copy of third-party C, and warnings in it are neither ours
# to fix nor ours to suppress.
set_source_files_properties(
    test_ota_http.cpp test_ota_manifest.cpp
    ../../src/ota_http.cpp ../../src/ota_source_manifest.cpp
    PROPERTIES COMPILE_OPTIONS "${MOLT_STRICT}")

# The rest of Molt -- what writes, arms, confirms, downloads -- on ESP-IDF's own
# esp_ota_ops.c, unmodified, over a flash in RAM that can lose power
# (fake_device.hpp). Only what lies below it is a stand-in, so what the boot
# records look like after an update is not something these tests assume.
get_filename_component(IDF_COMPONENTS ${CJSON_DIR}/../.. ABSOLUTE)
find_package(Threads REQUIRED)
add_executable(device_tests
    test_main.cpp
    test_device_update.cpp
    test_device_model.cpp
    test_device_http.cpp
    test_device_confirm.cpp
    test_device_log.cpp
    test_legacy_namespaces.cpp
    fake_device.cpp
    fake_http.cpp
    fake_rtos.cpp
    ../../src/logring.c
    ../../src/boot_records.cpp
    ../../src/last_update.cpp
    ../../src/ota.cpp
    ../../src/ota_confirm.cpp
    ../../src/ota_http.cpp
    ../../src/ota_image.cpp
    ../../src/ota_layout.cpp
    ../../src/ota_prefix.cpp
    ../../src/ota_progress.cpp
    ../../src/ota_pull.cpp
    ../../src/ota_push.cpp
    ../../src/ota_quiesce.cpp
    ../../src/ota_session.cpp
    ../../src/ota_source_github.cpp
    ../../src/ota_source_manifest.cpp
    ../../src/ota_version.cpp
    ../../src/remote_log.cpp
    ../../src/reset_reason.cpp
    ${IDF_COMPONENTS}/app_update/esp_ota_ops.c
    ${CJSON_DIR}/cJSON.c
)
# NVS as ESP-IDF builds it for its own host tests.
set(NVS_DIR ${IDF_COMPONENTS}/nvs_flash)
add_library(nvs STATIC
    ${NVS_DIR}/src/nvs_api.cpp
    ${NVS_DIR}/src/nvs_handle_locked.cpp
    ${NVS_DIR}/src/nvs_handle_simple.cpp
    ${NVS_DIR}/src/nvs_item_hash_list.cpp
    ${NVS_DIR}/src/nvs_page.cpp
    ${NVS_DIR}/src/nvs_pagemanager.cpp
    ${NVS_DIR}/src/nvs_partition.cpp
    ${NVS_DIR}/src/nvs_partition_lookup.cpp
    ${NVS_DIR}/src/nvs_partition_manager.cpp
    ${NVS_DIR}/src/nvs_platform.cpp
    ${NVS_DIR}/src/nvs_storage.cpp
    ${NVS_DIR}/src/nvs_types.cpp
)
target_compile_definitions(nvs PRIVATE LINUX_TARGET ESP_PLATFORM)
target_include_directories(nvs PUBLIC ${NVS_DIR}/include PRIVATE
    idf
    ${NVS_DIR}/private_include
    ${NVS_DIR}/src
    ${IDF_COMPONENTS}/esp_common/include
    ${IDF_COMPONENTS}/esp_partition/include
    ${IDF_COMPONENTS}/esp_rom/include
)
target_include_directories(device_tests PRIVATE
    ../../include
    idf
    ${CJSON_DIR}
    ${IDF_COMPONENTS}/app_update/include
    ${IDF_COMPONENTS}/bootloader_support/include
    ${IDF_COMPONENTS}/esp_app_format/include
    ${IDF_COMPONENTS}/esp_bootloader_format/include
    ${IDF_COMPONENTS}/esp_common/include
    ${IDF_COMPONENTS}/esp_partition/include
)
# Encrypted NVS is not compiled (it needs mbedTLS); nothing calls it, so what
# refers to it goes too.
target_compile_options(nvs PRIVATE -ffunction-sections)
target_link_options(device_tests PRIVATE -Wl,--gc-sections)
target_link_libraries(device_tests PRIVATE nvs Threads::Threads)
set_source_files_properties(
    test_device_update.cpp test_device_model.cpp test_device_http.cpp test_device_confirm.cpp
    test_device_log.cpp fake_device.cpp fake_http.cpp fake_rtos.cpp
    ../../src/boot_records.cpp ../../src/last_update.cpp
    ../../src/ota.cpp ../../src/ota_confirm.cpp ../../src/ota_layout.cpp
    ../../src/ota_progress.cpp ../../src/ota_pull.cpp ../../src/ota_push.cpp
    ../../src/ota_session.cpp ../../src/ota_source_github.cpp
    ../../src/remote_log.cpp ../../src/reset_reason.cpp
    PROPERTIES COMPILE_OPTIONS "${MOLT_STRICT}")
# The legacy short names are deprecated on purpose: using them must print a
# prompt, not fail the build. Warnings stay on, only the error is off.
set_source_files_properties(test_legacy_namespaces.cpp PROPERTIES COMPILE_OPTIONS
    "-Wall;-Wextra;-Werror;-Wno-error=deprecated-declarations")

enable_testing()
add_test(NAME host_tests COMMAND host_tests)
add_test(NAME device_tests COMMAND device_tests)
