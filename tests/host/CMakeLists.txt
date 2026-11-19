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
# needs esp_ota_ops or esp_http_client is deliberately absent from this list:
# those are proven by examples/component-smoke instead, and a stub good enough
# to fake them here would be testing the stub.
add_executable(host_tests
    test_main.cpp
    test_ota_pure.cpp
    test_ota_quiesce.cpp
    test_ota_layout.cpp
    test_ota_http.cpp
    test_ota_manifest.cpp
    test_ota_push.cpp
    test_logring.cpp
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
    test_ota_push.cpp test_logring.cpp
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

enable_testing()
add_test(NAME host_tests COMMAND host_tests)
