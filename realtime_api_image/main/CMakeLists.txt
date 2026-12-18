idf_component_register(SRCS "camera.c" "realtime_api_image.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp-tls mbedtls esp_timer heap
                             esp_driver_jpeg esp_driver_ppa)
