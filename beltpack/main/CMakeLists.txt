idf_component_register(SRCS "main.c" "audio.c" "bench.c" "pack_settings.c"
                       PRIV_REQUIRES otc_esp otc_drivers otc_audio otc_settings
                                     esp_driver_gpio esp_driver_i2s esp_adc esp_timer console)
