add_compile_options(-UNDEBUG)

add_executable(test_commander_state test_commander_state.cpp)
target_link_libraries(test_commander_state PRIVATE core_commander)
target_compile_options(test_commander_state PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
add_test(NAME commander_state COMMAND test_commander_state)

add_executable(test_crdt_sync test_crdt_sync.cpp)
target_link_libraries(test_crdt_sync PRIVATE core_commander wire_protocol)
target_compile_options(test_crdt_sync PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
add_test(NAME crdt_sync COMMAND test_crdt_sync)

add_executable(test_wire_protocol test_wire_protocol.cpp)
target_link_libraries(test_wire_protocol PRIVATE wire_protocol core_commander)
target_compile_options(test_wire_protocol PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
add_test(NAME wire_protocol COMMAND test_wire_protocol)

find_package(ZLIB REQUIRED)
find_program(NODE_EXECUTABLE node REQUIRED)

add_executable(test_web_bridge test_web_bridge.cpp)
target_link_libraries(test_web_bridge PRIVATE web_client core_commander hal_interface ZLIB::ZLIB)
target_compile_options(test_web_bridge PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
add_test(NAME web_bridge COMMAND test_web_bridge)

add_executable(test_event_log test_event_log.cpp)
target_link_libraries(test_event_log PRIVATE core_commander wire_protocol web_client hal_interface)
target_compile_options(test_event_log PRIVATE -fno-exceptions -fno-rtti -Wall -Wextra -Werror)
add_test(NAME event_log COMMAND test_event_log)

add_executable(test_ui_torture test_ui_torture.cpp)
target_link_libraries(test_ui_torture PRIVATE ui_lvgl core_commander wire_protocol hal_interface)
target_compile_options(test_ui_torture PRIVATE -Wall -Wextra -Werror)
add_test(NAME ui_torture COMMAND test_ui_torture)

add_executable(test_qr_ws_e2e test_qr_ws_e2e.cpp)
target_link_libraries(test_qr_ws_e2e PRIVATE ui_lvgl sim_host_net web_client core_commander wire_protocol hal_interface ZLIB::ZLIB)
target_compile_options(test_qr_ws_e2e PRIVATE -Wall -Wextra -Werror)
add_test(NAME qr_ws_e2e COMMAND test_qr_ws_e2e)

add_executable(test_owner_profiles_qol test_owner_profiles_qol.cpp)
target_link_libraries(test_owner_profiles_qol PRIVATE ui_lvgl sim_host_net web_client core_commander wire_protocol hal_interface ZLIB::ZLIB)
target_compile_options(test_owner_profiles_qol PRIVATE -Wall -Wextra -Werror)
add_test(NAME owner_profiles_qol COMMAND test_owner_profiles_qol)

add_executable(test_ota_and_semver test_ota_and_semver.cpp)
target_link_libraries(test_ota_and_semver PRIVATE ui_lvgl sim_host_net web_client core_commander wire_protocol hal_interface ZLIB::ZLIB)
target_compile_options(test_ota_and_semver PRIVATE -Wall -Wextra -Werror)
add_test(NAME ota_and_semver COMMAND test_ota_and_semver)

add_executable(test_v1_hardening test_v1_hardening.cpp)
target_link_libraries(test_v1_hardening PRIVATE ui_lvgl core_commander wire_protocol hal_interface)
target_compile_options(test_v1_hardening PRIVATE -Wall -Wextra -Werror)
add_test(NAME v1_hardening COMMAND test_v1_hardening)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(
    NAME release_tooling
    COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test_release_tooling.py"
            "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME web_ui_js
    COMMAND "${NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test_web_ui_js.mjs"
            "${CMAKE_SOURCE_DIR}/components/web_client/www/index.html"
            "$<TARGET_FILE:open_commander_sim>"
)
