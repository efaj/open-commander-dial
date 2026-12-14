cmake_minimum_required(VERSION 3.16)

set(OPEN_DIAL_GITHUB_REPO "efaj/open-commander-dial" CACHE STRING "GitHub owner/repo for OTA manifest URL")
if(OPEN_DIAL_GITHUB_REPO MATCHES "^([^/]+)/([^/]+)$")
    set(OPEN_DIAL_GH_OWNER "${CMAKE_MATCH_1}")
    set(OPEN_DIAL_GH_REPO "${CMAKE_MATCH_2}")
    set(OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL "https://${OPEN_DIAL_GH_OWNER}.github.io/${OPEN_DIAL_GH_REPO}/ota/manifest.json")
else()
    set(OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL "https://efaj.github.io/open-commander-dial/ota/manifest.json")
endif()
add_compile_definitions(OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL="${OPEN_DIAL_DEFAULT_OTA_MANIFEST_URL}")

if(DEFINED ENV{IDF_PATH} OR ESP_PLATFORM)
    # -------------------------------------------------------------------------
    # ESP-IDF v6.1+ Cross-Compilation Build Mode
    # -------------------------------------------------------------------------
    if(NOT DEFINED BOARD_PROFILE)
        set(BOARD_PROFILE "jc3636f118_s31" CACHE STRING "Target board profile under boards/")
    endif()

    set(EXTRA_COMPONENT_DIRS
        "${CMAKE_CURRENT_LIST_DIR}/components"
        "${CMAKE_CURRENT_LIST_DIR}/boards/${BOARD_PROFILE}"
    )
    set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/boards/${BOARD_PROFILE}/sdkconfig.defaults")

    include($ENV{IDF_PATH}/tools/cmake/project.cmake)
    project(open_commander_dial)
else()
    # -------------------------------------------------------------------------
    # Native Host Build Mode (Unit/CRDT Tests + SDL2 Simulator)
    # -------------------------------------------------------------------------
    project(open_commander_dial VERSION 0.1.0 LANGUAGES C CXX)

    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)

    option(BUILD_TESTING "Build pure C++20 unit and CRDT fuzz tests" ON)
    option(BUILD_HOST_SIM "Build SDL2 + LVGL 9 multi-resolution host simulator" ON)

    add_subdirectory(components/hal_interface)
    add_subdirectory(components/core_commander)
    add_subdirectory(components/wire_protocol)
    add_subdirectory(components/web_client)

    if(BUILD_HOST_SIM OR BUILD_TESTING)
        include(FetchContent)
        set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/components/ui_lvgl/lv_conf.h" CACHE PATH "" FORCE)
        set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/components/ui_lvgl/lv_conf.h" CACHE PATH "" FORCE)
        set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "" FORCE)
        set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "" FORCE)
        set(LV_CONF_BUILD_DISABLE_THORVG_INTERNAL ON CACHE BOOL "" FORCE)
        FetchContent_Declare(
            lvgl
            GIT_REPOSITORY https://github.com/lvgl/lvgl.git
            GIT_TAG        v9.2.2
            GIT_SHALLOW    TRUE
        )
        FetchContent_MakeAvailable(lvgl)

        add_subdirectory(components/ui_lvgl)
        add_subdirectory(host/sim_sdl2)
    endif()

    if(BUILD_TESTING)
        enable_testing()
        add_subdirectory(tests)
    endif()
endif()
