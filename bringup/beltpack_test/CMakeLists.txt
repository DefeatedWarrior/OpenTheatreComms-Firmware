# Beltpack bring-up test app. Build with ESP-IDF v6.1:
#   . ~/esp/esp-idf-v6.1/export.sh
#   idf.py build        (then: idf.py -p <port> flash monitor)
cmake_minimum_required(VERSION 3.22)

# The project's shared code: chip drivers, ESP-IDF glue, the test runner, the protocol library.
set(EXTRA_COMPONENT_DIRS "../../components" "../../common")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" STREQUAL "6.1")
    message(FATAL_ERROR "This project is pinned to ESP-IDF v6.1 (found "
                        "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}). See docs/DECISIONS.md.")
endif()

project(beltpack_test)
