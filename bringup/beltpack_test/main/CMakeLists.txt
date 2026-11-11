idf_component_register(SRCS "main.c" "audio.c"
                       PRIV_REQUIRES otc_bringup otc_esp otc_drivers lr20xx_driver
                                     esp_driver_gpio esp_driver_i2s esp_adc
                                     esp_psram spi_flash esp_hw_support)
