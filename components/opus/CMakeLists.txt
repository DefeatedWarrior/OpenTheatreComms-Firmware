# libopus 1.6.1, built from source in fixed point (see VENDORED.md). The same file builds it
# as an ESP-IDF component and as a host library for the unit tests.

# Read one source list out of upstream's makefile fragments, so the list of files to build
# is theirs, not a copy of it.
function(opus_mk_list mkfile name out)
    file(READ "${CMAKE_CURRENT_LIST_DIR}/${mkfile}" text)
    string(REPLACE "\\\n" " " text "${text}")
    string(REGEX MATCH "(^|\n)${name} *= *[^\n]*" match "${text}")
    string(REGEX REPLACE "(^|\n)${name} *= *" "" match "${match}")
    separate_arguments(items UNIX_COMMAND "${match}")
    set(${out} ${items} PARENT_SCOPE)
endfunction()

opus_mk_list(celt_sources.mk CELT_SOURCES celt_srcs)
opus_mk_list(silk_sources.mk SILK_SOURCES silk_srcs)
opus_mk_list(silk_sources.mk SILK_SOURCES_FIXED silk_fixed_srcs)
opus_mk_list(opus_sources.mk OPUS_SOURCES opus_srcs)
set(OPUS_SRCS ${celt_srcs} ${silk_srcs} ${silk_fixed_srcs} ${opus_srcs})

# Fixed-point arithmetic throughout (the same on the ESP32-S3, the ESP32-P4 and the Mac), no
# floating-point API, and working arrays on the caller's stack: the audio task needs a
# large stack, measured in milestone 1.
set(OPUS_DEFS OPUS_BUILD FIXED_POINT DISABLE_FLOAT_API VAR_ARRAYS PACKAGE_VERSION="1.6.1")
set(OPUS_PRIVATE_INCLUDES celt silk silk/fixed src)

if(ESP_PLATFORM)
    idf_component_register(SRCS ${OPUS_SRCS}
                           INCLUDE_DIRS "include"
                           PRIV_INCLUDE_DIRS ${OPUS_PRIVATE_INCLUDES})
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ${OPUS_DEFS})
    # Third-party code: build it for speed whatever the project's setting, and do not let
    # its warnings stop the build.
    target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -Wno-error)
    return()
endif()

cmake_minimum_required(VERSION 3.16)
project(opus C)
list(TRANSFORM OPUS_SRCS PREPEND "${CMAKE_CURRENT_LIST_DIR}/")
add_library(opus STATIC ${OPUS_SRCS})
target_include_directories(opus PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include")
foreach(dir ${OPUS_PRIVATE_INCLUDES})
    target_include_directories(opus PRIVATE "${CMAKE_CURRENT_LIST_DIR}/${dir}")
endforeach()
target_compile_definitions(opus PRIVATE ${OPUS_DEFS})
target_compile_options(opus PRIVATE -O2 -w)
