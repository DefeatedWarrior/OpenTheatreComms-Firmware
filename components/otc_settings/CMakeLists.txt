# OpenTheatreComms stored settings: a table of settings with their allowed values, kept in a
# store (NVS on the boards: components/otc_esp). Portable C: an ESP-IDF component and a host
# build with unit tests (tools/host_test.sh).

if(ESP_PLATFORM)
    idf_component_register(SRC_DIRS "src" INCLUDE_DIRS "include")
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(otc_settings C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(OTC_SANITIZE "Build the library and tests with ASan and UBSan" ON)
if(OTC_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

add_library(otc_settings STATIC src/settings.c)
target_include_directories(otc_settings PUBLIC include)
target_compile_options(otc_settings PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)

enable_testing()
add_executable(test_settings test/test_settings.c)
target_link_libraries(test_settings PRIVATE otc_settings)
target_include_directories(test_settings PRIVATE ../../common/test)
target_compile_options(test_settings PRIVATE -Wall -Wextra -Werror)
add_test(NAME settings COMMAND test_settings)
