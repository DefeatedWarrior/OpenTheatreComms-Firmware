# ESP-IDF glue shared by the bring-up apps and the firmware: board pin maps, the I2C bus the
# portable chip drivers run on, and the SPI layer Semtech's radio driver runs on.
idf_component_register(SRC_DIRS "src"
                       INCLUDE_DIRS "include"
                       REQUIRES otc_drivers esp_driver_spi
                       PRIV_REQUIRES esp_driver_i2c esp_driver_gpio esp_timer esp_rom lr20xx_driver)
