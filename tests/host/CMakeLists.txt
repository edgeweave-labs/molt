cmake_minimum_required(VERSION 3.16)
project(molt_host_tests LANGUAGES CXX)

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
    ../../src/ota_version.cpp
    ../../src/ota_image.cpp
    ../../src/ota_prefix.cpp
    ../../src/ota_quiesce.cpp
)
target_include_directories(host_tests PRIVATE ../../include)

# BorrowLink's run.sh sets -Wall -Wextra -Werror and it is the workspace's
# precedent for a shared library, so Molt matches it. Scoped per source rather
# than per target, because Task 4 adds ESP-IDF's cJSON to this executable and
# third-party C under -Werror fails on warnings nobody here can fix.
set(MOLT_STRICT -Wall -Wextra -Werror)
set_source_files_properties(
    test_main.cpp test_ota_pure.cpp test_ota_quiesce.cpp test_ota_layout.cpp
    ../../src/ota_version.cpp ../../src/ota_image.cpp
    ../../src/ota_prefix.cpp ../../src/ota_quiesce.cpp
    PROPERTIES COMPILE_OPTIONS "${MOLT_STRICT}")

enable_testing()
add_test(NAME host_tests COMMAND host_tests)
