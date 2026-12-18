idf_component_register(SRCS "voice_assistant_vision.c" "resample.c" "camera.c" "picture.c"
                            "image_message.c" "vision_turn.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp-tls mbedtls esp_timer heap
                             driver esp_driver_i2s esp_driver_i2c esp_driver_gpio
                             esp_driver_jpeg esp_driver_ppa)
