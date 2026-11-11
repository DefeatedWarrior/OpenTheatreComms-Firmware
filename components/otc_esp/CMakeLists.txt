# ESP-IDF glue shared by the bring-up apps and the firmware: board pin maps and the I2C bus
# the portable chip drivers run on.
idf_component_register(SRC_DIRS "src"
                       INCLUDE_DIRS "include"
                       REQUIRES otc_drivers
                       PRIV_REQUIRES esp_driver_i2c)
