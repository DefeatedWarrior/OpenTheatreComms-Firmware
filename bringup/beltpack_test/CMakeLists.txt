# Beltpack bring-up test app. Build with ESP-IDF v6.1:
#   . ~/esp/esp-idf-v6.1/export.sh
#   idf.py build        (then: idf.py -p <port> flash monitor)
cmake_minimum_required(VERSION 3.22)

# The project's shared code: chip drivers, ESP-IDF glue, the test runner, the protocol library.
set(EXTRA_COMPONENT_DIRS "../../components" "../../common")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Raise PWR_HOLD in the bootloader, before the app loads (shared with the beltpack firmware).
idf_build_set_property(BOOTLOADER_EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../boot/pwr_hold" APPEND)

if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" STREQUAL "6.1")
    message(FATAL_ERROR "This project is pinned to ESP-IDF v6.1 (found "
                        "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}). See docs/DECISIONS.md.")
endif()

project(beltpack_test)
