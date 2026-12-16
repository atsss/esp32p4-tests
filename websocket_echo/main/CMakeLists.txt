idf_component_register(SRCS "websocket_echo.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp-tls mbedtls esp_timer)
