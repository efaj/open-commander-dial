if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/commander_ui.cpp"
        INCLUDE_DIRS "include"
        REQUIRES core_commander hal_interface lvgl
    )
    target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
else()
    add_library(ui_lvgl STATIC
        src/commander_ui.cpp
    )
    target_include_directories(ui_lvgl PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(ui_lvgl PUBLIC core_commander hal_interface lvgl::lvgl)
    target_compile_features(ui_lvgl PUBLIC cxx_std_20)
    target_compile_options(ui_lvgl PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
endif()
