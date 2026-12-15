# ============================================================================
# shell/linux/ — Linux 极薄外壳核心、控制 CLI 与条件子目录挂载点
# 硬红线：严禁链接 dm_static / libuv / librime，仅允许 yw_shell_ipc (-> dm_plug_static)
#         与系统线程库及各自子目录独立探测的桌面前端库。
# ============================================================================

set_source_files_properties(
  "${CMAKE_CURRENT_SOURCE_DIR}/tray/yw_linux_ctl.c"
  PROPERTIES COMPILE_DEFINITIONS _GNU_SOURCE
)

add_library(yw_linux_shell_core STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_linux_ipc.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_linux_ui_model.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/tray/yw_linux_autostart.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/tray/yw_linux_ctl.c"
)

target_include_directories(yw_linux_shell_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tray"
  "${CMAKE_SOURCE_DIR}/src/proto"
)

target_compile_definitions(yw_linux_shell_core PRIVATE
  _POSIX_C_SOURCE=200809L
)

# 严格仅链接 yw_shell_ipc (-> dm_plug_static)，零 dm_static / libuv / librime
target_link_libraries(yw_linux_shell_core PUBLIC
  yw_shell_ipc
)

set_target_properties(yw_linux_shell_core PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  POSITION_INDEPENDENT_CODE ON
)
yw_apply_strict_flags(yw_linux_shell_core)

# ---- 独立轻量控制 CLI yiwei-ctl（纯 libc，0 GTK / 0 dm_static / 0 libuv / 0 librime） ----
add_executable(yiwei-ctl
  "${CMAKE_CURRENT_SOURCE_DIR}/tray/yw_linux_ctl.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/tray/yw_linux_ctl_main.c"
)

target_include_directories(yiwei-ctl PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/tray"
  "${DM_ROOT}/public/core/dm/include"
)

set_target_properties(yiwei-ctl PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
)
yw_apply_strict_flags(yiwei-ctl)

# ---- 跨平台核心与 UDS 自动化单测（C++20，-Wall -Wextra -Werror） ----
find_package(Threads REQUIRED)

add_executable(test_linux_shell
  "${CMAKE_CURRENT_SOURCE_DIR}/test_linux_shell.cpp"
)

target_compile_definitions(test_linux_shell PRIVATE
  YW_REPO_ROOT="${CMAKE_SOURCE_DIR}"
)

target_link_libraries(test_linux_shell PRIVATE
  yw_linux_shell_core
  Threads::Threads
)

set_target_properties(test_linux_shell PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
)
yw_apply_strict_flags(test_linux_shell)

if(YW_BUILD_TESTS)
  add_test(NAME test_linux_shell COMMAND test_linux_shell)
endif()

# ---- 原生 IBus 引擎与 GTK4 托盘子目录挂载点 ----
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ibus/CMakeLists.txt")
  add_subdirectory(ibus)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tray/CMakeLists.txt")
  add_subdirectory(tray)
endif()
