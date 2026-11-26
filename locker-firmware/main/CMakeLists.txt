idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    REQUIRES ws_client nfc door locker esp_driver_i2c esp_driver_gpio esp_wifi nvs_flash)
