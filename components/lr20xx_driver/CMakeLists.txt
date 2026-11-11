# Semtech's LR20xx radio driver, unmodified (see VENDORED.md). It needs the six lr20xx_hal_*
# functions from the project (the SPI, BUSY and reset layer).
if(ESP_PLATFORM)
    idf_component_register(SRC_DIRS "src" INCLUDE_DIRS "inc")
    # Third-party code: its warnings are not ours to fix, and must not break the build.
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error)
    return()
endif()
