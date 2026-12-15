# ============================================================================
# shell/win/ — Windows 10+ TSF COM DLL (yiwei_tsf.dll) + 托盘程序 (yiwei_tray.exe)
#
# 双构建模式：
#   1) 顶层子工程模式（原生 Windows 经 shell/CMakeLists.txt add_subdirectory(win)）；
#   2) 独立交叉编译模式（如 macOS/Linux 使用 llvm-mingw 或原生 Windows 直接 cmake -S shell/win）。
#
# 硬红线：
#   - 严禁链接 dm_static / libuv / librime / 任何非 Windows 系统动态库；
#   - 仅允许静态链入纯 libc 协议栈 dm_plug_static + yw_shell_ipc。
# ============================================================================

cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(_YW_WIN_STANDALONE ON)
else()
  set(_YW_WIN_STANDALONE OFF)
endif()

if(_YW_WIN_STANDALONE)
  project(YiweiWinShell VERSION 0.2.0 LANGUAGES C)
  set(CMAKE_C_STANDARD 11)
  set(CMAKE_C_STANDARD_REQUIRED ON)
  add_compile_definitions(
    YW_VERSION_STR="${PROJECT_VERSION}"
    YW_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    YW_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    YW_VERSION_PATCH=${PROJECT_VERSION_PATCH}
  )
endif()

get_filename_component(_YW_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(_YW_PROTO_DIR "${_YW_REPO_ROOT}/src/proto")
set(_YW_COMMON_DIR "${_YW_REPO_ROOT}/shell/common")

# 独立模式下直接编出零依赖静态库 dm_plug_static 与 yw_shell_ipc（零 libuv / 零 librime）
if(NOT TARGET yw_shell_ipc)
  set(DM_ROOT "" CACHE PATH "Path to DM v3.5.0+ repository root (https://github.com/dm-mdz/dm)")
  if(NOT DM_ROOT)
    if(DEFINED ENV{DM_ROOT} AND NOT "$ENV{DM_ROOT}" STREQUAL "")
      set(DM_ROOT "$ENV{DM_ROOT}")
    else()
      foreach(_yw_dm_name DM dm DM_simple)
        get_filename_component(_yw_dm_probe "${_YW_REPO_ROOT}/../${_yw_dm_name}" ABSOLUTE)
        if(EXISTS "${_yw_dm_probe}/public/plug/dm_plug/src/plug.c")
          set(DM_ROOT "${_yw_dm_probe}")
          break()
        endif()
      endforeach()
    endif()
  endif()
  if(NOT DM_ROOT OR NOT EXISTS "${DM_ROOT}/public/plug/dm_plug/src/plug.c")
    message(FATAL_ERROR
      "DM v3.5.0+ root not found for standalone Win shell build "
      "(pass -DDM_ROOT=<path> or clone https://github.com/dm-mdz/dm as ../DM or ../dm)")
  endif()

  add_library(yw_win_dm_plug STATIC
    "${DM_ROOT}/public/plug/dm_plug/src/plug.c"
  )
  target_include_directories(yw_win_dm_plug PUBLIC
    "${DM_ROOT}/public/plug/dm_plug/include"
    "${DM_ROOT}/public/core/dm/include"
  )
  set_target_properties(yw_win_dm_plug PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
  )

  add_library(yw_shell_ipc STATIC
    "${_YW_COMMON_DIR}/yw_shell_ipc.c"
    "${_YW_COMMON_DIR}/yw_shell_p1.c"
    "${_YW_COMMON_DIR}/yw_shell_p2.c"
    "${_YW_COMMON_DIR}/yw_shell_remote_asr.c"
    "${_YW_COMMON_DIR}/yw_shell_voice_fsm.c"
    "${_YW_COMMON_DIR}/yw_shell_voice_draft.c"
    "${_YW_COMMON_DIR}/yw_shell_voice_text.c"
    "${_YW_COMMON_DIR}/yw_shell_orb_fsm.c"
  )
  target_include_directories(yw_shell_ipc PUBLIC
    "${_YW_COMMON_DIR}"
    "${_YW_PROTO_DIR}"
  )
  target_link_libraries(yw_shell_ipc PUBLIC yw_win_dm_plug)
  set_target_properties(yw_shell_ipc PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
  )
else()
  get_target_property(_yw_ipc_srcs yw_shell_ipc SOURCES)
  if(NOT "${_YW_COMMON_DIR}/yw_shell_orb_fsm.c" IN_LIST _yw_ipc_srcs)
    target_sources(yw_shell_ipc PRIVATE "${_YW_COMMON_DIR}/yw_shell_orb_fsm.c")
  endif()
endif()

function(yw_win_apply_strict target_name)
  if(COMMAND yw_apply_strict_flags)
    yw_apply_strict_flags(${target_name})
  elseif(MSVC)
    target_compile_options(${target_name} PRIVATE /W4 /WX /utf-8 /wd4200 /wd4127)
    target_compile_definitions(${target_name} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target_name} PRIVATE -Wall -Wextra -Werror)
  endif()
endfunction()

# ---- 目标 1：Windows 10+ TSF COM DLL (yiwei_tsf.dll，纯 libc 0 线程薄壳) ----
set(_YW_TSF_IPC_TARGET yw_shell_ipc)
if(MSVC)
  # yiwei_tsf.dll 会被注入记事本/Edge/AppContainer 等任意第三方进程，
  # 必须全链路静态链接 CRT (/MT)，彻底脱离 VCRUNTIME140.dll 依赖。
  set(_YW_TSF_DM_ROOT "${DM_ROOT}")
  if(NOT _YW_TSF_DM_ROOT)
    if(DEFINED ENV{DM_ROOT} AND NOT "$ENV{DM_ROOT}" STREQUAL "")
      set(_YW_TSF_DM_ROOT "$ENV{DM_ROOT}")
    else()
      foreach(_yw_dm_name DM dm DM_simple)
        get_filename_component(_yw_dm_probe "${_YW_REPO_ROOT}/../${_yw_dm_name}" ABSOLUTE)
        if(EXISTS "${_yw_dm_probe}/public/plug/dm_plug/src/plug.c")
          set(_YW_TSF_DM_ROOT "${_yw_dm_probe}")
          break()
        endif()
      endforeach()
    endif()
  endif()
  if(NOT _YW_TSF_DM_ROOT OR NOT EXISTS "${_YW_TSF_DM_ROOT}/public/plug/dm_plug/src/plug.c")
    message(FATAL_ERROR "DM root not found for static-CRT yiwei_tsf build")
  endif()

  add_library(yiwei_tsf_dm_plug STATIC
    "${_YW_TSF_DM_ROOT}/public/plug/dm_plug/src/plug.c"
  )
  target_include_directories(yiwei_tsf_dm_plug PUBLIC
    "${_YW_TSF_DM_ROOT}/public/plug/dm_plug/include"
    "${_YW_TSF_DM_ROOT}/public/core/dm/include"
  )
  set_target_properties(yiwei_tsf_dm_plug PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
  )

  add_library(yiwei_tsf_ipc STATIC
    "${_YW_COMMON_DIR}/yw_shell_ipc.c"
    "${_YW_COMMON_DIR}/yw_shell_p1.c"
    "${_YW_COMMON_DIR}/yw_shell_p2.c"
    "${_YW_COMMON_DIR}/yw_shell_remote_asr.c"
    "${_YW_COMMON_DIR}/yw_shell_voice_fsm.c"
    "${_YW_COMMON_DIR}/yw_shell_voice_draft.c"
    "${_YW_COMMON_DIR}/yw_shell_voice_text.c"
    "${_YW_COMMON_DIR}/yw_shell_orb_fsm.c"
  )
  target_include_directories(yiwei_tsf_ipc PUBLIC
    "${_YW_COMMON_DIR}"
    "${_YW_PROTO_DIR}"
  )
  target_link_libraries(yiwei_tsf_ipc PUBLIC yiwei_tsf_dm_plug)
  set_target_properties(yiwei_tsf_ipc PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
  )
  yw_win_apply_strict(yiwei_tsf_ipc)
  set(_YW_TSF_IPC_TARGET yiwei_tsf_ipc)
endif()

add_library(yiwei_tsf SHARED
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_common.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_gfx.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_pipe.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_cand_wnd.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tsf_langbar.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tsf_reg.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tsf_edit.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tsf_dll.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yiwei_tsf.def"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tsf_res.rc"
)
target_include_directories(yiwei_tsf PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${_YW_PROTO_DIR}"
)
target_compile_definitions(yiwei_tsf PRIVATE
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  COBJMACROS
)
target_link_libraries(yiwei_tsf PRIVATE
  ${_YW_TSF_IPC_TARGET}
  kernel32
  user32
  gdi32
  advapi32
  ole32
  oleaut32
  uuid
)
set_target_properties(yiwei_tsf PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  PREFIX ""
  OUTPUT_NAME "yiwei_tsf"
)
if(MSVC)
  set_target_properties(yiwei_tsf PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
  )
endif()
if(MINGW)
  target_link_options(yiwei_tsf PRIVATE -Wl,--kill-at)
endif()
yw_win_apply_strict(yiwei_tsf)

# ---- 目标 2：Windows 统一单托盘程序 (yiwei_tray.exe：输入法 + 全局语音 + 浮球 + 截图与互联双页签) ----
option(YW_WIN_UIACCESS "Embed uiAccess=true manifest in yiwei_tray for signed Program Files installs" OFF)

add_executable(yiwei_tray WIN32
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_common.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_gfx.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_menu.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_pipe.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_icon.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_voice_coord.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_voice_bar.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_float_orb.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_upgrade.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_about.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_aux.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_p2.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_remote_asr.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_panel.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/tools/yw_tools_clip.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/tools/yw_tools_topo.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/tools/yw_tools_panel.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_main.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_res.rc"
)
target_include_directories(yiwei_tray PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/tools"
  "${_YW_PROTO_DIR}"
)
target_compile_definitions(yiwei_tray PRIVATE
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  COBJMACROS
)
target_link_libraries(yiwei_tray PRIVATE
  yw_shell_ipc
  kernel32
  user32
  gdi32
  advapi32
  shell32
  ole32
  oleaut32
  comctl32
  comdlg32
  dwmapi
  uuid
  wintrust
  crypt32
  winhttp
)
set_target_properties(yiwei_tray PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  OUTPUT_NAME "yiwei_tray"
)
if(MSVC)
  if(YW_WIN_UIACCESS)
    set(_yw_tray_manifest "${CMAKE_CURRENT_SOURCE_DIR}/yiwei_tray_uiaccess.manifest")
    set(_yw_tray_manifest_label "uiAccess=true")
    target_compile_definitions(yiwei_tray PRIVATE YW_WIN_UIACCESS_ENABLED=1)
  else()
    set(_yw_tray_manifest "${CMAKE_CURRENT_SOURCE_DIR}/yiwei_tray.manifest")
    set(_yw_tray_manifest_label "uiAccess=false")
    target_compile_definitions(yiwei_tray PRIVATE YW_WIN_UIACCESS_ENABLED=0)
  endif()

  # Disable automatic linker manifest generation so MSVC/MSBuild never merges a
  # conflicting uiAccess="false" trustInfo block; embed our exact manifest
  # (including Common-Controls v6, PerMonitorV2, Win10/11 compatibility, and
  # selected uiAccess level) via Windows SDK mt.exe.
  target_link_options(yiwei_tray PRIVATE "/MANIFEST:NO")
  set_property(TARGET yiwei_tray APPEND PROPERTY LINK_DEPENDS "${_yw_tray_manifest}")

  set(_yw_win_mt_exe "")
  if(CMAKE_MT AND EXISTS "${CMAKE_MT}")
    set(_yw_win_mt_exe "${CMAKE_MT}")
  else()
    find_program(_yw_win_mt_found NAMES mt mt.exe)
    if(_yw_win_mt_found)
      set(_yw_win_mt_exe "${_yw_win_mt_found}")
    else()
      set(_yw_sdk_mt_globs
        "C:/Program Files (x86)/Windows Kits/10/bin/*/x64/mt.exe"
        "C:/Program Files (x86)/Windows Kits/10/bin/*/arm64/mt.exe"
        "C:/Program Files (x86)/Windows Kits/10/bin/*/x86/mt.exe"
      )
      if(DEFINED ENV{WindowsSdkDir} AND NOT "$ENV{WindowsSdkDir}" STREQUAL "")
        file(TO_CMAKE_PATH "$ENV{WindowsSdkDir}" _yw_win_sdk_dir)
        list(PREPEND _yw_sdk_mt_globs "${_yw_win_sdk_dir}/bin/*/x64/mt.exe")
      endif()
      file(GLOB _yw_sdk_mt_candidates ${_yw_sdk_mt_globs})
      if(_yw_sdk_mt_candidates)
        list(SORT _yw_sdk_mt_candidates ORDER DESCENDING)
        list(GET _yw_sdk_mt_candidates 0 _yw_win_mt_exe)
      endif()
    endif()
  endif()

  if(NOT _yw_win_mt_exe)
    message(FATAL_ERROR "Windows SDK mt.exe not found; cannot embed manifest ${_yw_tray_manifest}")
  endif()

  add_custom_command(TARGET yiwei_tray POST_BUILD
    COMMAND "${_yw_win_mt_exe}" -nologo
      -manifest "${_yw_tray_manifest}"
      "-outputresource:$<TARGET_FILE:yiwei_tray>;#1"
    COMMENT "Embedding Windows manifest (${_yw_tray_manifest_label}) into yiwei_tray.exe"
    VERBATIM
  )
endif()
if(MINGW)
  target_link_options(yiwei_tray PRIVATE -municode)
endif()
yw_win_apply_strict(yiwei_tray)

# ---- 目标 3：Windows 外壳 L1 单元测试 (TC-L1-10 ~ TC-L1-14) ----
if(YW_BUILD_TESTS)
  add_executable(test_win_proto
    "${CMAKE_CURRENT_SOURCE_DIR}/test_win_proto.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_common.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_gfx.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_menu.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_voice_coord.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_voice_bar.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_win_float_orb.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_aux.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_remote_asr.c"
  )
  target_include_directories(test_win_proto PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${_YW_PROTO_DIR}"
  )
  target_compile_definitions(test_win_proto PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    COBJMACROS
  )
  target_link_libraries(test_win_proto PRIVATE
    yw_shell_ipc
    kernel32
    user32
    gdi32
    advapi32
    shell32
    ole32
    oleaut32
    uuid
    crypt32
    winhttp
  )
  set_target_properties(test_win_proto PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
  )
  yw_win_apply_strict(test_win_proto)
  add_test(NAME test_win_proto COMMAND test_win_proto)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/CMakeLists.txt")
  add_subdirectory(tools)
endif()
