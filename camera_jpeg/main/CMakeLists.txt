idf_component_register(SRCS "camera.c" "camera_jpeg.c"
                    INCLUDE_DIRS "."
                    REQUIRES esp_timer heap mbedtls esp_driver_jpeg esp_driver_ppa fatfs esp_driver_sdmmc
                    PRIV_REQUIRES esp_driver_sd_intf)
