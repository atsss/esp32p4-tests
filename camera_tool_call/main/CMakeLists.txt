idf_component_register(SRCS "camera_tool_call.c" "resample.c" "camera.c" "picture.c" "image_message.c"
                            "skill.c" "timer_skill.c" "look_skill.c" "alarm.c" "turn_record.c" "sd_log.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp-tls mbedtls esp_timer heap
                             driver esp_driver_i2s esp_driver_i2c esp_driver_gpio
                             esp_driver_jpeg esp_driver_ppa
                             fatfs sdmmc esp_driver_sdmmc vfs)
