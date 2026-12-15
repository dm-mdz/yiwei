# shell/win/tools/ — Windows 统一托盘 P2 面板/拓扑/剪贴板组件单测 (test_win_tools)
# 组件源码已合入 yiwei_tray.exe（单一 Windows 托盘应用）；本目录不再生成冗余 yiwei_tools.exe。

if(YW_BUILD_TESTS)
  get_filename_component(_YW_WIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
  get_filename_component(_YW_REPO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)

  add_executable(test_win_tools
    "${CMAKE_CURRENT_SOURCE_DIR}/test_win_tools.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_tools_clip.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_tools_topo.c"
  )
  target_include_directories(test_win_tools PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${_YW_WIN_DIR}"
    "${_YW_REPO_DIR}/src/proto"
  )
  target_compile_definitions(test_win_tools PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
  )
  target_link_libraries(test_win_tools PRIVATE
    yw_shell_ipc
    kernel32
    user32
    gdi32
  )
  set_target_properties(test_win_tools PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
  )
  yw_win_apply_strict(test_win_tools)
  add_test(NAME test_win_tools COMMAND test_win_tools)
endif()
