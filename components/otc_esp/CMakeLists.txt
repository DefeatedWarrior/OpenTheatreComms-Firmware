# ESP-IDF glue shared by the bring-up apps and the firmware: board pin maps, the I2C bus the
# portable chip drivers run on, the SPI layer Semtech's radio driver runs on, and the NVS store
# behind the stored settings.
idf_component_register(SRC_DIRS "src"
                       INCLUDE_DIRS "include"
                       REQUIRES otc_drivers otc_settings esp_driver_spi
                       PRIV_REQUIRES nvs_flash esp_driver_gptimer esp_driver_i2c esp_driver_gpio esp_timer esp_rom lr20xx_driver)
