# The OpenTheatreComms radio layer over Semtech's LR20xx driver. Portable C; built here as
# an ESP-IDF component.
idf_component_register(SRC_DIRS "src" INCLUDE_DIRS "include" PRIV_REQUIRES lr20xx_driver)
