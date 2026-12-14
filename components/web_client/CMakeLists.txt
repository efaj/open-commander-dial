set(WEB_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(WEB_GENERATED_HPP "${WEB_GENERATED_DIR}/web/web_assets.hpp")

if(NOT CMAKE_SCRIPT_MODE_FILE)
    file(MAKE_DIRECTORY "${WEB_GENERATED_DIR}/web")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_custom_command(
        OUTPUT "${WEB_GENERATED_HPP}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${WEB_GENERATED_DIR}/web"
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_web.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/www/index.html"
                "${WEB_GENERATED_HPP}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/www/index.html"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/embed_web.py"
        COMMENT "Embedding gzipped mobile web client (<16 KB)"
        VERBATIM
    )

    add_custom_target(web_client_assets DEPENDS "${WEB_GENERATED_HPP}")
endif()

if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/json_bridge.cpp"
        INCLUDE_DIRS "include" "${WEB_GENERATED_DIR}"
        REQUIRES core_commander hal_interface
    )
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        add_dependencies(${COMPONENT_LIB} web_client_assets)
    endif()
    target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
else()
    add_library(web_client STATIC
        src/json_bridge.cpp
        "${WEB_GENERATED_HPP}"
    )
    add_dependencies(web_client web_client_assets)
    target_include_directories(web_client PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${WEB_GENERATED_DIR}"
    )
    target_link_libraries(web_client PUBLIC core_commander hal_interface)
    target_compile_features(web_client PUBLIC cxx_std_20)
    target_compile_options(web_client PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
endif()
