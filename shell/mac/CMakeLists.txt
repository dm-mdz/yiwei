# ============================================================================
# shell/mac/ — macOS 14+ 双独立进程外壳：
#   1) Yiwei.app      (IMKit 输入法宿主进程 + 离线语音，0 P2 依赖)
#      硬红线：严禁链接 dm_static / libuv / librime，仅允许链接 yw_shell_ipc
#              (-> dm_plug_static) 与 macOS 系统框架！
#   2) YiweiTools.app (独立状态栏辅助工具进程：截图/长截屏/OCR/键鼠共享，0 输入法/语音依赖)
#      设计边界：独立于输入法宿主进程运行，按设计在进程内直接内嵌 yiwei_tools_core
#              （绝不进入 Yiwei.app 输入法宿主进程）；其薄壳 UI 库 yw_mac_tools_core
#              本身仅依赖 yw_shell_ipc 与系统框架。
# ============================================================================

if(NOT APPLE)
  return()
endif()

if(TARGET yw_shell_ipc)
  get_target_property(_yw_ipc_srcs yw_shell_ipc SOURCES)
  if(NOT "${CMAKE_SOURCE_DIR}/shell/common/yw_shell_orb_fsm.c" IN_LIST _yw_ipc_srcs)
    target_sources(yw_shell_ipc PRIVATE "${CMAKE_SOURCE_DIR}/shell/common/yw_shell_orb_fsm.c")
  endif()
endif()

# ---- 公共薄壳基础库（主题 / 6 苇图标 / 守护进程拉起 / UDS 客户端） ----
add_library(yw_mac_shell_common STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_theme.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_icon.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_daemon_launcher.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_uds_client.m"
)

target_include_directories(yw_mac_shell_common PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_SOURCE_DIR}/src/proto"
)

target_link_libraries(yw_mac_shell_common PUBLIC
  yw_shell_ipc
  "-framework Cocoa"
  "-framework Carbon"
  "-framework Security"
  "-framework QuartzCore"
)

target_compile_options(yw_mac_shell_common PRIVATE
  -fobjc-arc
  -Wall
  -Wextra
  -Werror
)

# ---- 1) 纯输入法 + 离线语音核心（Yiwei.app 专用，0 P2 代码） ----
add_library(yw_mac_shell_core STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_cand_window.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_voice_window.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_voice_menu.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_float_orb.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_popover_content.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_remote_asr.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_popover.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_voice_draft.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_input_controller.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_input_controller_voice.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_input_controller_menu.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_voice_inject.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_global_voice_coord.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_updater.m"
)

target_link_libraries(yw_mac_shell_core PUBLIC
  yw_mac_shell_common
  "-framework InputMethodKit"
  "-framework AVFoundation"
)

target_compile_options(yw_mac_shell_core PRIVATE
  -fobjc-arc
  -Wall
  -Wextra
  -Werror
)

# ---- 2) 独立小工具核心（YiweiTools.app 专用，0 输入法/语音代码） ----
add_library(yw_mac_tools_core STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_p2_bridge.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_share_map_view.m"
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_p2_panel.m"
)

target_link_libraries(yw_mac_tools_core PUBLIC
  yw_mac_shell_common
  "-framework ServiceManagement"
  "-framework UserNotifications"
)

target_compile_options(yw_mac_tools_core PRIVATE
  -fobjc-arc
  -Wall
  -Wextra
  -Werror
)

# ---- 构建期从唯一纯矢量源 ime_icon.pdf 派生 Retina 双分辨率单色模板 ime_icon.tiff ----
set(YW_MAC_IME_ICON_PDF "${CMAKE_CURRENT_SOURCE_DIR}/assets/ime_icon.pdf")
set(YW_MAC_IME_ICON_TIFF "${CMAKE_CURRENT_BINARY_DIR}/ime_icon.tiff")

add_executable(yw_mac_gen_ime_tiff
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_gen_ime_tiff.c"
)

target_link_libraries(yw_mac_gen_ime_tiff PRIVATE
  "-framework CoreFoundation"
  "-framework CoreGraphics"
  "-framework ImageIO"
)

target_compile_options(yw_mac_gen_ime_tiff PRIVATE
  -Wall
  -Wextra
  -Werror
)

add_custom_command(
  OUTPUT "${YW_MAC_IME_ICON_TIFF}"
  COMMAND "$<TARGET_FILE:yw_mac_gen_ime_tiff>"
          "${YW_MAC_IME_ICON_PDF}"
          "${YW_MAC_IME_ICON_TIFF}"
  DEPENDS yw_mac_gen_ime_tiff "${YW_MAC_IME_ICON_PDF}"
  COMMENT "Rasterizing HiDPI ime_icon.tiff (@1x 18px + @2x 36px) from ime_icon.pdf"
  VERBATIM
)

set_source_files_properties("${YW_MAC_IME_ICON_TIFF}" PROPERTIES
  GENERATED TRUE
)

add_custom_target(yw_mac_ime_icon_tiff_asset
  DEPENDS "${YW_MAC_IME_ICON_TIFF}"
)

# ---- Yiwei.app (MACOSX_BUNDLE, IMKit) ----
set(YW_MAC_RESOURCES
  "${CMAKE_CURRENT_SOURCE_DIR}/assets/Yiwei.icns"
  "${YW_MAC_IME_ICON_PDF}"
)

set(YW_MAC_IME_RESOURCES
  ${YW_MAC_RESOURCES}
  "${YW_MAC_IME_ICON_TIFF}"
)

add_executable(Yiwei MACOSX_BUNDLE
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_main.m"
  ${YW_MAC_IME_RESOURCES}
)

set_target_properties(Yiwei PROPERTIES
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
  RESOURCE "${YW_MAC_IME_RESOURCES}"
  OUTPUT_NAME "Yiwei"
)

add_dependencies(Yiwei yw_mac_ime_icon_tiff_asset)

target_link_libraries(Yiwei PRIVATE
  yw_mac_shell_core
)

target_link_options(Yiwei PRIVATE
  -ObjC
)

target_compile_options(Yiwei PRIVATE
  -fobjc-arc
  -Wall
  -Wextra
  -Werror
)

# ---- YiweiTools.app (MACOSX_BUNDLE, 独立状态栏工具，进程内直接内嵌 yiwei_tools_core P2 服务) ----
add_executable(YiweiTools MACOSX_BUNDLE
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_mac_tools_main.m"
  ${YW_MAC_RESOURCES}
)

set_target_properties(YiweiTools PROPERTIES
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info-Tools.plist"
  RESOURCE "${YW_MAC_RESOURCES}"
  OUTPUT_NAME "YiweiTools"
)

target_link_libraries(YiweiTools PRIVATE
  yw_mac_tools_core
  yiwei_tools_core
)

target_compile_options(YiweiTools PRIVATE
  -fobjc-arc
  -Wall
  -Wextra
  -Werror
)

# ---- test_mac_shell (Objective-C 单元与联调测试，同时覆盖输入法与小工具) ----
find_package(Threads REQUIRED)

add_executable(test_mac_shell
  "${CMAKE_CURRENT_SOURCE_DIR}/test_mac_shell.m"
)

target_link_libraries(test_mac_shell PRIVATE
  yw_mac_shell_core
  yw_mac_tools_core
  Threads::Threads
)

target_link_options(test_mac_shell PRIVATE
  -ObjC
)

target_compile_options(test_mac_shell PRIVATE
  -fobjc-arc
  -Wall
  -Wextra
  -Werror
)

add_dependencies(test_mac_shell yw_mac_ime_icon_tiff_asset)

target_compile_definitions(test_mac_shell PRIVATE
  YW_MAC_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
  YW_MAC_IME_ICON_TIFF="${YW_MAC_IME_ICON_TIFF}"
  YW_MAC_INFO_PLIST="${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
)

if(YW_BUILD_TESTS)
  add_test(NAME test_mac_shell COMMAND test_mac_shell)
endif()
