cmake_minimum_required(VERSION 3.16)

# Molt's own repository root is the component. ESP-IDF treats a path in
# EXTRA_COMPONENT_DIRS that itself contains a CMakeLists.txt as one component
# rather than a directory of them, which is what makes this two levels up
# rather than three.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../..")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(molt_component_smoke)
