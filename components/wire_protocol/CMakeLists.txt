if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/packets.cpp"
        INCLUDE_DIRS "include"
        REQUIRES core_commander
    )
    target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
else()
    add_library(wire_protocol STATIC
        src/packets.cpp
    )
    target_include_directories(wire_protocol PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(wire_protocol PUBLIC core_commander)
    target_compile_features(wire_protocol PUBLIC cxx_std_20)
    target_compile_options(wire_protocol PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
endif()
