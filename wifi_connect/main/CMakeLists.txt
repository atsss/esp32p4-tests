idf_component_register(SRCS "wifi_connect.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_client esp-tls mbedtls)
