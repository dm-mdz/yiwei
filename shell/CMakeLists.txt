# ============================================================================
# shell/ — 三端极薄外壳子目录（M-01：W3-common / W3-mac / W3-win / W3-linux 挂载点）
# 硬红线：本目录下全部目标严禁链接 dm_static / dm / librime，仅允许 dm_plug_static。
# ============================================================================

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_ipc.c")
  set(YW_SHELL_COMMON_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_ipc.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_p1.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_p2.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_remote_asr.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_voice_fsm.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_voice_draft.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_voice_text.c"
  )
  if(UNIX)
    list(APPEND YW_SHELL_COMMON_SOURCES
      "${CMAKE_CURRENT_SOURCE_DIR}/common/yw_shell_uds_posix.c"
    )
  endif()
  add_library(yw_shell_ipc STATIC ${YW_SHELL_COMMON_SOURCES})
  target_include_directories(yw_shell_ipc PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/common"
    "${CMAKE_SOURCE_DIR}/src/proto"
  )
  target_link_libraries(yw_shell_ipc PUBLIC dm_plug_static)
  set_target_properties(yw_shell_ipc PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
  )
  yw_apply_strict_flags(yw_shell_ipc)
endif()
if(APPLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mac/CMakeLists.txt")
  add_subdirectory(mac)
endif()
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/win/CMakeLists.txt")
  add_subdirectory(win)
endif()
if(UNIX AND NOT APPLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/linux/CMakeLists.txt")
  add_subdirectory(linux)
endif()
