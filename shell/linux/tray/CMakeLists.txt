# ============================================================================
# shell/linux/tray/ — YW-081 GTK4 统一托盘宿主 yiwei_tray 与独立单测
# 硬红线：严禁链接 dm_static / libuv / librime；仅依赖 yw_linux_shell_core、
#         GTK4、GIO (GDBus)、libsecret-1（可选）与系统数学库。
# ============================================================================

if(UNIX AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(YW_GTK4 QUIET IMPORTED_TARGET gtk4)
    pkg_check_modules(YW_GIO QUIET IMPORTED_TARGET gio-2.0 gio-unix-2.0)
    pkg_check_modules(YW_GDK_PIXBUF QUIET IMPORTED_TARGET gdk-pixbuf-2.0)
    pkg_check_modules(YW_TRAY_SECRET QUIET IMPORTED_TARGET libsecret-1)
  endif()

  if(YW_GTK4_FOUND AND YW_GIO_FOUND)
    add_library(yw_linux_tray_objs STATIC
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_linux_evdev.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_sni.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_panel.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_panel_p2.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_p2_bridge.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_voice_ui.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/../share/yw_linux_share_clip.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/../share/yw_linux_share_kvm.c"
    )

    target_include_directories(yw_linux_tray_objs PUBLIC
      "${CMAKE_CURRENT_SOURCE_DIR}"
      "${CMAKE_CURRENT_SOURCE_DIR}/../share"
    )

    # 第三方头目录标记为 SYSTEM，保 -Wall -Wextra -Werror 零告警
    target_include_directories(yw_linux_tray_objs SYSTEM PUBLIC
      ${YW_GTK4_INCLUDE_DIRS}
      ${YW_GIO_INCLUDE_DIRS}
    )

    target_compile_definitions(yw_linux_tray_objs PRIVATE
      _POSIX_C_SOURCE=200809L
      $<$<NOT:$<CONFIG:Release,RelWithDebInfo,MinSizeRel>>:YW_LINUX_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../assets">
    )

    target_link_libraries(yw_linux_tray_objs PUBLIC
      yw_linux_shell_core
      PkgConfig::YW_GTK4
      PkgConfig::YW_GIO
      m
    )

    if(YW_GDK_PIXBUF_FOUND)
      target_compile_definitions(yw_linux_tray_objs PRIVATE YW_HAVE_GDK_PIXBUF=1)
      target_include_directories(yw_linux_tray_objs SYSTEM PUBLIC
        ${YW_GDK_PIXBUF_INCLUDE_DIRS}
      )
      target_link_libraries(yw_linux_tray_objs PUBLIC PkgConfig::YW_GDK_PIXBUF)
    endif()

    if(YW_TRAY_SECRET_FOUND)
      target_compile_definitions(yw_linux_tray_objs PRIVATE YW_HAVE_LIBSECRET=1)
      target_include_directories(yw_linux_tray_objs SYSTEM PUBLIC
        ${YW_TRAY_SECRET_INCLUDE_DIRS}
      )
      target_link_libraries(yw_linux_tray_objs PUBLIC PkgConfig::YW_TRAY_SECRET)
    endif()

    set_target_properties(yw_linux_tray_objs PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED ON
    )
    yw_apply_strict_flags(yw_linux_tray_objs)

    add_executable(yiwei_tray
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_tray_main.c"
    )
    target_compile_definitions(yiwei_tray PRIVATE _GNU_SOURCE)

    target_link_libraries(yiwei_tray PRIVATE
      yw_linux_tray_objs
    )

    set_target_properties(yiwei_tray PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED ON
    )
    yw_apply_strict_flags(yiwei_tray)

    if(YW_BUILD_TESTS)
      add_executable(test_linux_tray
        "${CMAKE_CURRENT_SOURCE_DIR}/test_linux_tray.c"
      )
      target_compile_definitions(test_linux_tray PRIVATE _POSIX_C_SOURCE=200809L)
      target_link_libraries(test_linux_tray PRIVATE
        yw_linux_tray_objs
      )
      set_target_properties(test_linux_tray PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
      )
      yw_apply_strict_flags(test_linux_tray)
      add_test(NAME test_linux_tray COMMAND test_linux_tray)

      add_executable(test_linux_share_bridge
        "${CMAKE_CURRENT_SOURCE_DIR}/../share/test_linux_share_bridge.c"
      )
      target_compile_definitions(test_linux_share_bridge PRIVATE _POSIX_C_SOURCE=200809L)
      target_link_libraries(test_linux_share_bridge PRIVATE
        yw_linux_tray_objs
      )
      set_target_properties(test_linux_share_bridge PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
      )
      yw_apply_strict_flags(test_linux_share_bridge)
      add_test(NAME test_linux_share_bridge COMMAND test_linux_share_bridge)
    endif()
  else()
    message(STATUS "GTK4 or GIO not found; yiwei_tray and test_linux_tray skipped")
  endif()
endif()
