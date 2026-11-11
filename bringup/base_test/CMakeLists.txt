# Base station bring-up test app. Build with ESP-IDF v6.1:
#   . ~/esp/esp-idf-v6.1/export.sh
#   idf.py build        (then: idf.py -p <port> flash monitor)
# For a NANO whose ESP32-P4 is older than revision 3.0, see docs/BRINGUP.md.
cmake_minimum_required(VERSION 3.22)

set(EXTRA_COMPONENT_DIRS "../../components" "../../common")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" STREQUAL "6.1")
    message(FATAL_ERROR "This project is pinned to ESP-IDF v6.1 (found "
                        "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}). See docs/DECISIONS.md.")
endif()

project(base_test)
