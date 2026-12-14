add_library(sim_host_net STATIC
    src/lan_ip_resolver.cpp
    src/posix_ws_server.cpp
    src/file_nvs_store.cpp
    src/sim_ota_client.cpp
)

target_include_directories(sim_host_net PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_link_libraries(sim_host_net PUBLIC
    core_commander
    hal_interface
    web_client
)

target_compile_features(sim_host_net PUBLIC cxx_std_20)
target_compile_options(sim_host_net PRIVATE -Wall -Wextra -Werror)

if(BUILD_HOST_SIM)
    find_package(SDL2 REQUIRED)
    find_package(PNG REQUIRED)

    add_executable(open_commander_sim
        src/main.cpp
        src/sdl_board_hal.cpp
        src/udp_peer_transport.cpp
        src/png_dump.cpp
    )

    target_include_directories(open_commander_sim PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        ${SDL2_INCLUDE_DIRS}
    )

    target_link_libraries(open_commander_sim PRIVATE
        sim_host_net
        core_commander
        wire_protocol
        hal_interface
        ui_lvgl
        web_client
        ${SDL2_LIBRARIES}
        PNG::PNG
    )

    target_compile_features(open_commander_sim PRIVATE cxx_std_20)
    target_compile_options(open_commander_sim PRIVATE -Wall -Wextra -Werror)
endif()
