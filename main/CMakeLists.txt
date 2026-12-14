idf_component_register(
    SRCS "app_main.cpp"
    INCLUDE_DIRS "."
    REQUIRES core_commander wire_protocol hal_interface ui_lvgl web_client esp_common_net ${BOARD_PROFILE} nvs_flash esp_timer
)
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
