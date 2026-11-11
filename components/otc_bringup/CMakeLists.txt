# Bring-up test runner and the radio tests shared by bringup/beltpack_test and bringup/base_test.
idf_component_register(SRC_DIRS "src"
                       INCLUDE_DIRS "include"
                       REQUIRES otc_esp
                       PRIV_REQUIRES console esp_timer esp_driver_gpio otc_radio)
