# OpenTheatreComms audio library: the Opus wrapper, the playout (jitter) buffer, the
# drift-correcting sample buffer and the mixer. Portable C: an ESP-IDF component and a host
# build with unit tests (tools/host_test.sh).

if(ESP_PLATFORM)
    idf_component_register(SRC_DIRS "src" INCLUDE_DIRS "include" PRIV_REQUIRES opus)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(otc_audio C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# libopus itself, exactly as the firmware builds it (fixed point), without the sanitizers.
add_subdirectory(../opus opus)

option(OTC_SANITIZE "Build the library and tests with ASan and UBSan" ON)
if(OTC_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

add_library(otc_audio STATIC src/codec.c src/jitter.c src/resync.c src/mix.c src/limiter.c)
target_include_directories(otc_audio PUBLIC include)
target_link_libraries(otc_audio PRIVATE opus)
target_compile_options(otc_audio PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)

enable_testing()
foreach(t codec jitter mix limiter)
    add_executable(test_${t} test/test_${t}.c)
    target_link_libraries(test_${t} PRIVATE otc_audio m)
    target_include_directories(test_${t} PRIVATE ../../common/test)
    target_compile_options(test_${t} PRIVATE -Wall -Wextra -Werror)
    # The tests' tones use M_PI, which glibc hides in strict C11 (macOS always has it).
    target_compile_definitions(test_${t} PRIVATE _DEFAULT_SOURCE)
    add_test(NAME ${t} COMMAND test_${t})
endforeach()

# The mixer vectors shared with the Go server (see common/CMakeLists.txt).
add_executable(gen_mix_vectors test/gen_mix_vectors.c)
target_link_libraries(gen_mix_vectors PRIVATE otc_audio)
target_compile_options(gen_mix_vectors PRIVATE -Wall -Wextra -Werror)
add_test(NAME mix_vectors COMMAND gen_mix_vectors --check ${CMAKE_CURRENT_SOURCE_DIR}/testdata/mix_vectors.txt)
