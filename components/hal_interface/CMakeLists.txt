if(ESP_PLATFORM)
    idf_component_register(
        INCLUDE_DIRS "include"
    )
    target_compile_options(${COMPONENT_LIB} INTERFACE
        $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++20 -fno-exceptions -fno-rtti>
        -Wall -Wextra -Werror
    )
else()
    add_library(hal_interface INTERFACE)
    target_include_directories(hal_interface INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_compile_features(hal_interface INTERFACE cxx_std_20)
    target_compile_options(hal_interface INTERFACE
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>
        -Wall -Wextra -Werror
    )
endif()
