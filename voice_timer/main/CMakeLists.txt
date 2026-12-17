idf_component_register(SRCS "voice_timer.c" "resample.c" "skill.c" "timer_skill.c" "alarm.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp-tls mbedtls esp_timer
                             driver esp_driver_i2s esp_driver_i2c esp_driver_gpio)
