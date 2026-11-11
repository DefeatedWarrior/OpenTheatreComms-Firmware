# OpenTheatreComms chip drivers: IO expander, LED driver, OLED, fuel gauge, accelerometer.
# They talk to the hardware only through otc/drv/i2c.h, so the same code is an ESP-IDF
# component and a host build with unit tests (tools/host_test.sh).

if(ESP_PLATFORM)
    idf_component_register(SRC_DIRS "src" INCLUDE_DIRS "include")
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(otc_drivers C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(OTC_SANITIZE "Build the library and tests with ASan and UBSan" ON)
if(OTC_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

add_library(otc_drivers STATIC
    src/tca9555.c
    src/lp5024.c
    src/max17048.c
    src/lis3dh.c
    src/nau88c22.c
    src/sh1106.c
    src/gfx.c)
target_include_directories(otc_drivers PUBLIC include)
target_compile_options(otc_drivers PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)

enable_testing()
add_executable(test_drivers test/test_drivers.c)
target_link_libraries(test_drivers PRIVATE otc_drivers)
# The small test helper header is shared with the protocol library's tests.
target_include_directories(test_drivers PRIVATE ../../common/test)
target_compile_options(test_drivers PRIVATE -Wall -Wextra -Werror)
add_test(NAME drivers COMMAND test_drivers)

add_executable(font_preview test/font_preview.c)
target_link_libraries(font_preview PRIVATE otc_drivers)
