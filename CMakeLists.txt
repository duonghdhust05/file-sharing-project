cmake_minimum_required(VERSION 3.16)
project(FileSharingProject VERSION 2.0.0 LANGUAGES C)

# Ngôn ngữ thống nhất: C11 thuần + POSIX (docs/C-MIGRATION-PLAN.md, SDD v2.0)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(NOT UNIX)
    message(FATAL_ERROR "FSP v2.0 dùng POSIX socket + pthread: hãy build trên Linux (hoặc WSL).")
endif()

# -std=c11 nghiêm ngặt ẩn các API POSIX (getaddrinfo, sigaction, nanosleep...) -> bật lại
add_compile_definitions(_POSIX_C_SOURCE=200809L)
add_compile_options(-Wall -Wextra -Wpedantic)

find_package(Threads REQUIRED)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)

# libfsp_common (M1 & M2): dùng chung cho server, CLI và GUI
add_library(fsp_common STATIC
    src/common/fsp_socket.c
    src/common/fsp_packet.c
    src/common/fsp_crc32.c
    src/common/fsp_json.c
    src/common/fsp_sha256.c
)
target_include_directories(fsp_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fsp_common PUBLIC Threads::Threads)

# Server core (M1-M3): dispatcher + server + auth/user/perm + VFS/Transfer/Search.
add_library(fsp_server_core STATIC
    src/server/fsp_dispatcher.c
    src/server/fsp_server.c
    src/server/fsp_user.c
    src/server/fsp_session.c
    src/server/fsp_perm.c
    src/server/fsp_auth_handler.c
    src/server/fsp_vfs.c
    src/server/fsp_transfer.c
    src/server/fsp_search.c
)
target_link_libraries(fsp_server_core PUBLIC fsp_common)

add_executable(fsp_server src/server/server_main.c)
target_link_libraries(fsp_server PRIVATE fsp_server_core)

# Client SDK (fsp_client_api): Tầng API mạng dùng chung cho CLI và GTK GUI (M4)
add_library(fsp_client_api STATIC
    src/client_api/fsp_client_api.c
    src/client_api/fsp_i18n.c
)
target_include_directories(fsp_client_api PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fsp_client_api PUBLIC fsp_common)

# CLI Client (M4.1 - NFR-H2): không phụ thuộc GTK/X11
add_library(fsp_cli_core STATIC
    src/client_cli/cli_cmd.c
)
target_include_directories(fsp_cli_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fsp_cli_core PUBLIC fsp_client_api)

add_executable(fsp_client_cli src/client_cli/cli_main.c)
target_link_libraries(fsp_client_cli PRIVATE fsp_cli_core fsp_client_net)

# Client Multi-threaded Network Layer (M4.2 - NFR-F1): pthread + callback seam cho GTK g_idle_add
add_library(fsp_client_net STATIC
    src/client_net.c
)
target_include_directories(fsp_client_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fsp_client_net PUBLIC fsp_client_api Threads::Threads)

# Logic màn hình Đăng nhập/Đăng ký tách khỏi GTK 3 để test headless dưới ASan/UBSan/TSan (M4.3)
add_library(fsp_gui_login_logic STATIC
    src/client_gui/gui_login_logic.c
)
target_include_directories(fsp_gui_login_logic PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fsp_gui_login_logic PUBLIC fsp_client_net)

# Logic màn hình chính 2 ngăn & nhật ký tách khỏi GTK 3 để test headless (M4.4)
add_library(fsp_gui_main_logic STATIC
    src/client_gui/gui_main_logic.c
)
target_include_directories(fsp_gui_main_logic PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(fsp_gui_main_logic PUBLIC fsp_client_net)

# Client GUI GTK 3 (M4.3+): build có điều kiện khi hệ thống có pkg-config + gtk+-3.0 (không ép lên CI headless)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(GTK3 QUIET gtk+-3.0)
endif()
if(GTK3_FOUND)
    add_executable(fsp_client_gui
        src/client_gui/gui_main.c
        src/client_gui/gui_login.c
        src/client_gui/gui_dialogs.c
    )
    target_include_directories(fsp_client_gui SYSTEM PRIVATE ${GTK3_INCLUDE_DIRS})
    target_link_libraries(fsp_client_gui PRIVATE fsp_gui_login_logic fsp_gui_main_logic ${GTK3_LIBRARIES})
    target_compile_options(fsp_client_gui PRIVATE ${GTK3_CFLAGS_OTHER})
endif()

# ---------------------------------------------------------------------------
# Kiểm thử CTest
# ---------------------------------------------------------------------------
enable_testing()

add_executable(fsp_test_search tests/test_search.c)
target_link_libraries(fsp_test_search PRIVATE fsp_server_core)
add_test(NAME FSP_M3_Search COMMAND fsp_test_search)
set_tests_properties(FSP_M3_Search PROPERTIES TIMEOUT 120)

add_executable(fsp_test_folder_transfer tests/test_folder_transfer.c)
target_link_libraries(fsp_test_folder_transfer PRIVATE fsp_server_core)
add_test(NAME FSP_M3_Folder_Transfer COMMAND fsp_test_folder_transfer)
set_tests_properties(FSP_M3_Folder_Transfer PROPERTIES TIMEOUT 120)

add_executable(fsp_test_vfs tests/test_vfs.c)
target_link_libraries(fsp_test_vfs PRIVATE fsp_server_core)
add_test(NAME FSP_Probe5_VFS COMMAND fsp_test_vfs)

add_executable(fsp_test_vfs_commands tests/test_vfs_commands.c)
target_link_libraries(fsp_test_vfs_commands PRIVATE fsp_server_core)
add_test(NAME FSP_M3_VFS_Commands COMMAND fsp_test_vfs_commands)
set_tests_properties(FSP_M3_VFS_Commands PROPERTIES TIMEOUT 120)

add_executable(fsp_test_transfer tests/test_transfer.c)
target_link_libraries(fsp_test_transfer PRIVATE fsp_server_core)
add_test(NAME FSP_Probe4_Transfer COMMAND fsp_test_transfer)
set_tests_properties(FSP_Probe4_Transfer PROPERTIES TIMEOUT 120)
add_test(NAME FSP_M3_Transfer_Large COMMAND fsp_test_transfer --large)
set_tests_properties(FSP_M3_Transfer_Large PROPERTIES TIMEOUT 300)

add_executable(fsp_test_protocol tests/test_protocol.c)
target_link_libraries(fsp_test_protocol PRIVATE fsp_common)
add_test(NAME FSP_Protocol_Contract COMMAND fsp_test_protocol)

add_executable(fsp_test_packet tests/test_packet.c)
target_link_libraries(fsp_test_packet PRIVATE fsp_common)
add_test(NAME FSP_Probe1_Packet COMMAND fsp_test_packet)

add_executable(fsp_test_json tests/test_json.c)
target_link_libraries(fsp_test_json PRIVATE fsp_common)
add_test(NAME FSP_Json COMMAND fsp_test_json)

add_executable(fsp_test_auth_permissions tests/test_auth_permissions.c)
target_link_libraries(fsp_test_auth_permissions PRIVATE fsp_server_core)
add_test(NAME FSP_M2_Auth_Permissions COMMAND fsp_test_auth_permissions)

add_executable(fsp_test_network_core tests/test_network_core.c)
target_link_libraries(fsp_test_network_core PRIVATE fsp_server_core)
add_test(NAME FSP_Network_Core_Integration COMMAND fsp_test_network_core)
set_tests_properties(FSP_Network_Core_Integration PROPERTIES TIMEOUT 120)

add_executable(fsp_test_client_api tests/test_client_api.c)
target_link_libraries(fsp_test_client_api PRIVATE fsp_client_api fsp_server_core)
add_test(NAME FSP_M4_Client_API COMMAND fsp_test_client_api)
set_tests_properties(FSP_M4_Client_API PROPERTIES TIMEOUT 60)

add_executable(fsp_test_client_cli tests/test_client_cli.c)
target_link_libraries(fsp_test_client_cli PRIVATE fsp_cli_core fsp_server_core)
add_test(NAME FSP_M4_Client_CLI COMMAND fsp_test_client_cli)
set_tests_properties(FSP_M4_Client_CLI PROPERTIES TIMEOUT 60)

add_executable(fsp_test_client_net tests/test_client_net.c)
target_link_libraries(fsp_test_client_net PRIVATE fsp_client_net fsp_server_core)
add_test(NAME FSP_M4_Client_Net COMMAND fsp_test_client_net)
set_tests_properties(FSP_M4_Client_Net PROPERTIES TIMEOUT 60)

add_executable(fsp_test_gui_login tests/test_gui_login.c)
target_link_libraries(fsp_test_gui_login PRIVATE fsp_gui_login_logic fsp_server_core)
add_test(NAME FSP_M4_GUI_Login COMMAND fsp_test_gui_login)
set_tests_properties(FSP_M4_GUI_Login PROPERTIES TIMEOUT 60)

add_executable(fsp_test_gui_main tests/test_gui_main.c)
target_link_libraries(fsp_test_gui_main PRIVATE fsp_gui_main_logic)
add_test(NAME FSP_M4_GUI_Main COMMAND fsp_test_gui_main)
set_tests_properties(FSP_M4_GUI_Main PROPERTIES TIMEOUT 60)

add_executable(fsp_test_concurrency tests/test_concurrency.c)
target_link_libraries(fsp_test_concurrency PRIVATE fsp_client_net fsp_server_core)
add_test(NAME FSP_M4_Concurrency_Probe6 COMMAND fsp_test_concurrency)
set_tests_properties(FSP_M4_Concurrency_Probe6 PROPERTIES TIMEOUT 120)
