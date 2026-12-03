idf_component_register(SRCS "main.c" "audio.c" "bench.c" "pack_settings.c" "frame_test.c" "radio.c"
                       PRIV_REQUIRES otc_esp otc_radio otc_drivers otc_audio otc_settings common nvs_flash
                                     esp_driver_gpio esp_driver_i2s esp_driver_ledc esp_adc esp_timer console spi_flash)
