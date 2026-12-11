# The beltpack's user interface logic and screens (otc/ui.h). Portable C with no hardware
# calls: an ESP-IDF component, and a host build with unit tests (tools/host_test.sh).

if(ESP_PLATFORM)
    idf_component_register(SRCS "src/ui.c" "src/ui_draw.c" "src/ui_setup.c" "src/ui_pair.c" "src/ui_game.c" INCLUDE_DIRS "include"
                           REQUIRES common otc_drivers)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(otc_ui C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(OTC_SANITIZE "Build the library and tests with ASan and UBSan" ON)
if(OTC_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# The key logic and the drawing calls it builds on, compiled straight from their sources.
add_library(otc_ui STATIC src/ui.c src/ui_draw.c src/ui_setup.c src/ui_pair.c src/ui_game.c ../../common/src/keys.c ../otc_drivers/src/gfx.c)
target_include_directories(otc_ui PUBLIC include ../../common/include ../otc_drivers/include)
target_compile_options(otc_ui PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)

enable_testing()
add_executable(test_ui test/test_ui.c)
target_link_libraries(test_ui PRIVATE otc_ui)
target_include_directories(test_ui PRIVATE ../../common/test)
target_compile_options(test_ui PRIVATE -Wall -Wextra -Werror)
add_test(NAME ui COMMAND test_ui)
