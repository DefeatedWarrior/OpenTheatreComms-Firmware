# OpenTheatreComms shared protocol library.
#
# Inside an ESP-IDF project this folder is a component. On its own it is a host build with
# unit tests:
#   cmake -S common -B build/common -G Ninja && cmake --build build/common && ctest --test-dir build/common
# (or run tools/host_test.sh, which does all of that).

if(ESP_PLATFORM)
    idf_component_register(SRC_DIRS "src" INCLUDE_DIRS "include")
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(otc_common C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# The library and its tests are built with the address and undefined-behaviour sanitizers, so
# a parser that reads past a buffer fails the test instead of passing by luck. This must come
# before the targets are defined.
option(OTC_SANITIZE "Build the library and tests with ASan and UBSan" ON)
if(OTC_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

add_library(otc_common STATIC
    src/protocol.c
    src/frame.c
    src/hop.c
    src/ctrl.c
    src/keys.c
    src/mac.c
    src/crypto.c
    src/pair.c
    src/battery.c
    src/sync.c
    src/pack_link.c
    src/cell.c
    src/vbase.c)
target_include_directories(otc_common PUBLIC include)
target_compile_options(otc_common PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)

enable_testing()
foreach(t protocol frame_hop ctrl keys sync link vbase crypto pair battery)
    add_executable(test_${t} test/test_${t}.c)
    target_link_libraries(test_${t} PRIVATE otc_common)
    target_compile_options(test_${t} PRIVATE -Wall -Wextra -Werror)
    add_test(NAME ${t} COMMAND test_${t})
endforeach()
target_link_libraries(test_link PRIVATE m)

# The protocol vectors shared with the Go server: this fails if testdata/vectors.txt is not
# what the code produces (tools/update_vectors.sh rewrites it).
add_executable(gen_vectors test/gen_vectors.c)
target_link_libraries(gen_vectors PRIVATE otc_common)
target_compile_options(gen_vectors PRIVATE -Wall -Wextra -Werror)
add_test(NAME vectors COMMAND gen_vectors --check ${CMAKE_CURRENT_SOURCE_DIR}/testdata/vectors.txt)
