idf_component_register(SRCS "main.c" "audio.c" "bench.c" "pack_settings.c" "frame_test.c" "radio.c" "ui_task.c" "device.c" "setup_mode.c"
                       PRIV_REQUIRES otc_esp otc_radio otc_drivers otc_audio otc_settings otc_ui common nvs_flash
                                     esp_driver_gpio esp_driver_i2s esp_driver_ledc esp_driver_pcnt esp_adc esp_timer console spi_flash esp_app_format
                                     app_update bootloader_support esp_wifi esp_netif esp_event esp_http_server
                                     lwip espressif__qrcode
                       EMBED_TXTFILES "setup_page.html"
                       LDFRAGMENTS "linker.lf")
