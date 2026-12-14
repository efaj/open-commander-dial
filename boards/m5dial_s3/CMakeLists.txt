idf_component_register(
    SRCS "board_hal.cpp"
    INCLUDE_DIRS "."
    REQUIRES hal_interface lvgl nvs_flash esp_driver_gpio esp_driver_i2c esp_driver_spi esp_driver_ledc esp_lcd espressif__esp_lcd_gc9a01
)
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
