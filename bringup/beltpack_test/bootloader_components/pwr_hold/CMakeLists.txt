idf_component_register(SRCS "hooks.c" PRIV_REQUIRES esp_rom soc)

# The bootloader's hook functions are weak, so the linker would drop this library unless a
# symbol from it is explicitly required.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bootloader_hooks_include")
