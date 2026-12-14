if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/commander_engine.cpp" "src/event_log.cpp" "src/match_checkpoint.cpp" "src/owner_config.cpp" "src/ota_manifest.cpp"
        INCLUDE_DIRS "include"
        REQUIRES hal_interface
    )
    target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
else()
    add_library(core_commander STATIC
        src/commander_engine.cpp
        src/event_log.cpp
        src/match_checkpoint.cpp
        src/owner_config.cpp
        src/ota_manifest.cpp
    )
    target_include_directories(core_commander PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(core_commander PUBLIC hal_interface)
    target_compile_features(core_commander PUBLIC cxx_std_20)
    target_compile_options(core_commander PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
endif()
