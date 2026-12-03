idf_component_register(SRCS "main.c" "audio.c" "bench.c" "pack_settings.c" "frame_test.c" "radio.c" "ui_task.c"
                       PRIV_REQUIRES otc_esp otc_radio otc_drivers otc_audio otc_settings otc_ui common nvs_flash
                                     esp_driver_gpio esp_driver_i2s esp_driver_ledc esp_driver_pcnt esp_adc esp_timer console spi_flash esp_app_format)
