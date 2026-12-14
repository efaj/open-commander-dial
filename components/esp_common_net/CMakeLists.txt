if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/esp_now_transport.cpp" "src/wifi_http_bridge.cpp" "src/github_ota.cpp"
        INCLUDE_DIRS "include"
        REQUIRES core_commander wire_protocol hal_interface web_client nvs_flash esp_http_server app_update esp_timer esp_wifi esp_netif esp_http_client esp_https_ota mbedtls
    )
    target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
endif()
