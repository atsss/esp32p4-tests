idf_component_register(SRCS "audio_record_file.c"
                    INCLUDE_DIRS "."
                    REQUIRES fatfs esp_driver_sdmmc esp_driver_i2s esp_driver_i2c esp_driver_gpio
                    PRIV_REQUIRES esp_driver_sd_intf)
