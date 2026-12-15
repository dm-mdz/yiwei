# ============================================================================
# shell/linux/capture/ — YW-097 Linux 完整截图、标注、贴图、长截屏与离线 OCR
# 依赖：yiwei_capture_core、GTK4、Cairo、GIO (GDBus)、libpng、m；
#       可选：Apache-2.0 Tesseract C API（HAVE_TESSERACT）、PangoCairo。
# ============================================================================

set(YW_LINUX_CAP_ENABLED FALSE)

if(UNIX AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(YW_CAP_GTK4 QUIET IMPORTED_TARGET gtk4)
    pkg_check_modules(YW_CAP_CAIRO QUIET IMPORTED_TARGET cairo)
    pkg_check_modules(YW_CAP_GIO QUIET IMPORTED_TARGET gio-2.0 gio-unix-2.0)
    pkg_check_modules(YW_CAP_PNG QUIET IMPORTED_TARGET libpng)
    pkg_check_modules(YW_CAP_PANGOCAIRO QUIET IMPORTED_TARGET pangocairo)
    pkg_check_modules(YW_CAP_TESSERACT QUIET IMPORTED_TARGET tesseract)
  endif()

  if(YW_CAP_GTK4_FOUND AND YW_CAP_CAIRO_FOUND AND YW_CAP_GIO_FOUND AND YW_CAP_PNG_FOUND)
    set(_yw_lnx_cap_dir "${CMAKE_SOURCE_DIR}/shell/linux/capture")

    add_library(yw_linux_cap_objs STATIC
      "${_yw_lnx_cap_dir}/yw_linux_capture.c"
      "${_yw_lnx_cap_dir}/yw_linux_cap_annot.c"
      "${_yw_lnx_cap_dir}/yw_linux_cap_icons.c"
      "${_yw_lnx_cap_dir}/yw_linux_cap_overlay.c"
      "${_yw_lnx_cap_dir}/yw_linux_cap_pin.c"
      "${_yw_lnx_cap_dir}/yw_linux_cap_ocr.c"
      "${_yw_lnx_cap_dir}/yw_linux_cap_scroll.c"
    )

    target_include_directories(yw_linux_cap_objs PUBLIC
      "${_yw_lnx_cap_dir}"
      "${CMAKE_SOURCE_DIR}/src"
      "${CMAKE_SOURCE_DIR}/src/proto"
    )

    target_include_directories(yw_linux_cap_objs SYSTEM PUBLIC
      ${YW_CAP_GTK4_INCLUDE_DIRS}
      ${YW_CAP_CAIRO_INCLUDE_DIRS}
      ${YW_CAP_GIO_INCLUDE_DIRS}
      ${YW_CAP_PNG_INCLUDE_DIRS}
    )

    target_compile_definitions(yw_linux_cap_objs PRIVATE
      _POSIX_C_SOURCE=200809L
    )

    target_link_libraries(yw_linux_cap_objs PUBLIC
      yiwei_capture_core
      PkgConfig::YW_CAP_GTK4
      PkgConfig::YW_CAP_CAIRO
      PkgConfig::YW_CAP_GIO
      PkgConfig::YW_CAP_PNG
      m
    )

    if(YW_CAP_TESSERACT_FOUND)
      target_compile_definitions(yw_linux_cap_objs PUBLIC HAVE_TESSERACT=1)
      target_include_directories(yw_linux_cap_objs SYSTEM PUBLIC
        ${YW_CAP_TESSERACT_INCLUDE_DIRS}
      )
      target_link_libraries(yw_linux_cap_objs PUBLIC PkgConfig::YW_CAP_TESSERACT)
      message(STATUS "Yiwei_C: Linux capture offline OCR enabled (Tesseract ${YW_CAP_TESSERACT_VERSION})")
    else()
      message(STATUS "Yiwei_C: Tesseract not found; Linux capture built without HAVE_TESSERACT")
    endif()

    if(YW_CAP_PANGOCAIRO_FOUND)
      target_compile_definitions(yw_linux_cap_objs PUBLIC YW_HAVE_PANGOCAIRO=1)
      target_include_directories(yw_linux_cap_objs SYSTEM PUBLIC
        ${YW_CAP_PANGOCAIRO_INCLUDE_DIRS}
      )
      target_link_libraries(yw_linux_cap_objs PUBLIC PkgConfig::YW_CAP_PANGOCAIRO)
    endif()

    set_target_properties(yw_linux_cap_objs PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED ON
    )
    yw_apply_strict_flags(yw_linux_cap_objs)

    if(YW_BUILD_TESTS)
      add_executable(test_linux_capture
        "${_yw_lnx_cap_dir}/test_linux_capture.c"
      )
      target_compile_definitions(test_linux_capture PRIVATE _POSIX_C_SOURCE=200809L)
      target_link_libraries(test_linux_capture PRIVATE yw_linux_cap_objs)
      set_target_properties(test_linux_capture PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
      )
      yw_apply_strict_flags(test_linux_capture)
      add_test(NAME test_linux_capture COMMAND test_linux_capture)
    endif()

    set(YW_LINUX_CAP_ENABLED TRUE)
  else()
    message(STATUS "Yiwei_C: GTK4/Cairo/GIO/libpng incomplete; yiwei_capture falls back to stub")
  endif()
endif()
