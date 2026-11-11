# Bring-up test runner used by bringup/beltpack_test and bringup/base_test.
idf_component_register(SRC_DIRS "src"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES console esp_timer)
