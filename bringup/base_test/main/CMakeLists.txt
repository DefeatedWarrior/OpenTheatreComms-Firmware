idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES otc_bringup otc_esp otc_drivers
                                     esp_driver_gpio esp_driver_rmt esp_eth esp_netif esp_event
                                     esp_psram spi_flash esp_hw_support)
