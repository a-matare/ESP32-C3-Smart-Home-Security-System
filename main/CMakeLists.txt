idf_component_register(
    SRCS "blink_example_main.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_driver_i2c
        esp_driver_gpio
        esp_timer
        espressif__ssd1306
        espressif__esp_rainmaker
        rmaker_app_network
        rmaker_app_reset
        rmaker_app_insights
        nvs_flash
        esp_event
)