# ============================================================================
# src/ — yiwei_core 核心库与 yiwei_d 守护进程（W1-A/B 与 W2-A/B 在此增量扩展）
# ============================================================================

set(YW_PLAT_SOURCES
  plat/yw_plat_path.c
  plat/yw_plat_rand.c
  plat/yw_plat_proc.c
  plat/yw_plat_verify.c
  plat/yw_plat_proc_pipe.c
  plat/yw_plat_secret.c
  plat/yw_plat_http_common.c
)

if(APPLE)
  list(APPEND YW_PLAT_SOURCES plat/yw_plat_http_mac.m)
elseif(WIN32)
  list(APPEND YW_PLAT_SOURCES plat/yw_plat_http_win.c)
else()
  list(APPEND YW_PLAT_SOURCES plat/yw_plat_http_linux.c)
endif()

set(YW_SERVICE_SOURCES
  common/yw_dict_tsv.c
  service/yw_cfg.c
  service/yw_ime_state.c
  service/yw_rime_svc.c
  service/yw_fix.c
  service/yw_rerank.c
  service/yw_cand_pipe.c
  service/yw_hotword.c
  service/yw_manifest.c
  service/yw_audio_cap.c
  service/yw_asr_remote.c
  service/yw_asr_svc.c
  service/yw_asr_worker.c
  service/yw_voice_pipe.c
  service/yw_updater.c
  service/yw_p2_sup.c
)

set(YW_SCENARIO_SOURCES
  scenario/yw_sc_ime.c
  scenario/yw_sc_ctrl.c
  scenario/yw_sc_voice.c
  scenario/yw_sc_p2.c
  scenario/yw_sc_p2_proxy.c
)

if(YW_BUILD_IME_DAEMON)
  add_library(yiwei_core STATIC
    ${YW_PLAT_SOURCES}
    ${YW_SERVICE_SOURCES}
    ${YW_SCENARIO_SOURCES}
    daemon.c
  )
  add_dependencies(yiwei_core yw_rime_data)
  target_include_directories(yiwei_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/proto"
  )
  target_link_libraries(yiwei_core PUBLIC dm_static dm_yyjson dm_monocypher yw_librime)
  if(TARGET yw_miniaudio)
    target_link_libraries(yiwei_core PUBLIC yw_miniaudio)
    target_compile_definitions(yiwei_core PRIVATE YW_HAVE_MINIAUDIO=1)
  endif()
  if(TARGET yw_sherpa_onnx)
    target_link_libraries(yiwei_core PUBLIC yw_sherpa_onnx)
    target_compile_definitions(yiwei_core PRIVATE YW_HAVE_SHERPA_ONNX=1)
  endif()
  yw_apply_strict_flags(yiwei_core)

  if(APPLE)
    set_source_files_properties(plat/yw_plat_http_mac.m PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(yiwei_core PUBLIC
      "-framework CoreFoundation"
      "-framework Foundation"
      "-framework Security")
  elseif(WIN32)
    target_link_libraries(yiwei_core PUBLIC winhttp advapi32 bcrypt wintrust crypt32)
  else()
    target_link_libraries(yiwei_core PUBLIC m)
    find_package(CURL QUIET)
    if(CURL_FOUND)
      target_compile_definitions(yiwei_core PUBLIC YW_HAVE_LIBCURL=1)
      target_link_libraries(yiwei_core PUBLIC CURL::libcurl)
    endif()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(YW_LIBSECRET QUIET IMPORTED_TARGET libsecret-1)
      if(YW_LIBSECRET_FOUND)
        target_compile_definitions(yiwei_core PUBLIC YW_HAVE_LIBSECRET=1)
        target_include_directories(yiwei_core SYSTEM PUBLIC ${YW_LIBSECRET_INCLUDE_DIRS})
        target_link_libraries(yiwei_core PUBLIC PkgConfig::YW_LIBSECRET)
      endif()
    endif()
  endif()

  add_executable(yiwei_d
    main.c
  )
  target_link_libraries(yiwei_d PRIVATE yiwei_core)
  yw_apply_strict_flags(yiwei_d)
  if(UNIX AND NOT APPLE)
    set(_yw_d_build_rpath "\$ORIGIN/../lib/yiwei")
    if(YW_HAVE_SHERPA_ONNX AND YW_SHERPA_ROOT)
      list(APPEND _yw_d_build_rpath "${YW_SHERPA_ROOT}/lib")
    endif()
    set_target_properties(yiwei_d PROPERTIES
      BUILD_RPATH "${_yw_d_build_rpath}"
      INSTALL_RPATH "\$ORIGIN/../lib/yiwei"
      INSTALL_RPATH_USE_LINK_PATH TRUE)
  endif()
endif()

# ---- P2-W2 跨机互联守护进程 yiwei_share_d（零 librime / 零语音依赖 / 权限解耦） ----
set(YW_SHARE_SOURCES
  plat/yw_plat_path.c
  plat/yw_plat_rand.c
  plat/yw_plat_proc.c
  plat/yw_plat_verify.c
  plat/yw_plat_safe_recv.c
  share/yw_share_crypto.c
  share/yw_share_net.c
  share/yw_share_xfer.c
  share/yw_share_ctrl.c
)
if(APPLE)
  list(APPEND YW_SHARE_SOURCES plat/yw_plat_share_input_mac.m)
else()
  list(APPEND YW_SHARE_SOURCES plat/yw_plat_share_input.c)
endif()

add_library(yiwei_share_core STATIC
  ${YW_SHARE_SOURCES}
)
target_include_directories(yiwei_share_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/proto"
)
target_link_libraries(yiwei_share_core PUBLIC dm_static dm_monocypher)
yw_apply_strict_flags(yiwei_share_core)

if(APPLE)
  target_link_libraries(yiwei_share_core PUBLIC
    "-framework ApplicationServices"
    "-framework Carbon"
    "-framework CoreFoundation"
    "-framework CoreGraphics"
    "-framework Security"
  )
elseif(WIN32)
  target_link_libraries(yiwei_share_core PUBLIC user32 advapi32 bcrypt wintrust)
else()
  target_link_libraries(yiwei_share_core PUBLIC m pthread)
endif()

add_executable(yiwei_share_d
  share/yw_share_main.c
)
target_link_libraries(yiwei_share_d PRIVATE yiwei_share_core)
yw_apply_strict_flags(yiwei_share_d)

# ---- P2-W3 按需截图工作进程 yiwei_capture（独立二进制，零污染 Yiwei 主壳、零 librime） ----
set(YW_CAPTURE_CORE_SOURCES
  plat/yw_plat_path.c
  plat/yw_plat_rand.c
  plat/yw_plat_proc.c
  plat/yw_plat_verify.c
  capture/yw_stitch.c
  capture/yw_cap_core.c
)

add_library(yiwei_capture_core STATIC
  ${YW_CAPTURE_CORE_SOURCES}
)
target_include_directories(yiwei_capture_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/proto"
)
target_link_libraries(yiwei_capture_core PUBLIC dm_static)
yw_apply_strict_flags(yiwei_capture_core)

if(APPLE)
  target_link_libraries(yiwei_capture_core PUBLIC
    "-framework CoreFoundation"
    "-framework Security"
  )
elseif(WIN32)
  target_link_libraries(yiwei_capture_core PUBLIC advapi32 bcrypt wintrust)
else()
  target_link_libraries(yiwei_capture_core PUBLIC m pthread)
endif()

if(APPLE)
  set(YW_CAPTURE_PLAT_SOURCES
    "${CMAKE_SOURCE_DIR}/shell/mac/capture/yw_mac_capture.m"
    "${CMAKE_SOURCE_DIR}/shell/mac/capture/yw_mac_capture_overlay.m"
  )
  set_source_files_properties(${YW_CAPTURE_PLAT_SOURCES} PROPERTIES COMPILE_FLAGS "-fobjc-arc")
elseif(WIN32)
  set(YW_CAPTURE_PLAT_SOURCES
    "${CMAKE_SOURCE_DIR}/shell/win/capture/yw_cap_plat_win.c"
    "${CMAKE_SOURCE_DIR}/shell/win/capture/yw_cap_win_long.c"
    "${CMAKE_SOURCE_DIR}/shell/win/capture/yw_cap_win_pin.c"
    "${CMAKE_SOURCE_DIR}/shell/win/capture/yw_cap_win_annot.c"
    "${CMAKE_SOURCE_DIR}/shell/win/capture/yw_cap_win_ocr.cpp"
    "${CMAKE_SOURCE_DIR}/shell/win/yw_win_menu.c"
  )
else()
  set(YW_LINUX_CAP_ENABLED FALSE)
  if(EXISTS "${CMAKE_SOURCE_DIR}/shell/linux/capture/CMakeLists.txt")
    include("${CMAKE_SOURCE_DIR}/shell/linux/capture/CMakeLists.txt")
  endif()
  if(YW_LINUX_CAP_ENABLED)
    set(YW_CAPTURE_PLAT_SOURCES)
  else()
    set(YW_CAPTURE_PLAT_SOURCES
      capture/yw_cap_plat_stub.c
    )
  endif()
endif()

add_executable(yiwei_capture
  capture/yw_cap_main.c
  ${YW_CAPTURE_PLAT_SOURCES}
)
target_link_libraries(yiwei_capture PRIVATE yiwei_capture_core)
if(UNIX AND NOT APPLE AND YW_LINUX_CAP_ENABLED)
  target_link_libraries(yiwei_capture PRIVATE yw_linux_cap_objs)
endif()
yw_apply_strict_flags(yiwei_capture)
if(APPLE)
  target_link_libraries(yiwei_capture PRIVATE
    "-framework Cocoa"
    "-framework ScreenCaptureKit"
    "-framework Vision"
    "-framework CoreGraphics"
    "-framework ImageIO"
    "-framework UniformTypeIdentifiers"
    "-framework ApplicationServices"
    "-framework QuartzCore"
  )
  if(YW_BUILD_TESTS)
    add_executable(test_mac_ocr
      "${CMAKE_SOURCE_DIR}/shell/mac/capture/test_mac_ocr.m"
      ${YW_CAPTURE_PLAT_SOURCES}
    )
    set_source_files_properties("${CMAKE_SOURCE_DIR}/shell/mac/capture/test_mac_ocr.m"
      PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(test_mac_ocr PRIVATE
      yiwei_capture_core
      "-framework Cocoa"
      "-framework ScreenCaptureKit"
      "-framework Vision"
      "-framework CoreGraphics"
      "-framework ImageIO"
      "-framework UniformTypeIdentifiers"
      "-framework ApplicationServices"
      "-framework QuartzCore"
    )
    target_compile_options(test_mac_ocr PRIVATE -Wall -Wextra -Werror)
    add_test(NAME test_mac_ocr COMMAND test_mac_ocr)
  endif()
elseif(WIN32)
  target_include_directories(yiwei_capture PRIVATE
    "${CMAKE_SOURCE_DIR}/shell/common"
  )
  target_link_libraries(yiwei_capture PRIVATE
    user32
    gdi32
    dwmapi
    ole32
    shell32
    comdlg32
    windowscodecs
    uuid
  )
  if(YW_BUILD_TESTS)
    add_executable(test_win_ocr
      "${CMAKE_SOURCE_DIR}/shell/win/capture/test_win_ocr.c"
      "${CMAKE_SOURCE_DIR}/shell/win/capture/yw_cap_win_ocr.cpp"
    )
    target_include_directories(test_win_ocr PRIVATE
      "${CMAKE_SOURCE_DIR}/shell/win/capture"
      "${CMAKE_CURRENT_SOURCE_DIR}"
      "${CMAKE_CURRENT_SOURCE_DIR}/proto"
    )
    target_link_libraries(test_win_ocr PRIVATE
      yiwei_capture_core
      user32
      gdi32
      ole32
    )
    yw_apply_strict_flags(test_win_ocr)
    add_test(NAME test_win_ocr COMMAND test_win_ocr)
  endif()
endif()

# ---- 工具箱 P2 核心服务静态库（零 librime/sherpa/llama/miniaudio/curl，供 YiweiTools 内嵌与 yiwei_tools_d 复用） ----
add_library(yiwei_tools_core STATIC
  tools_svc.c
  plat/yw_plat_path.c
  plat/yw_plat_rand.c
  plat/yw_plat_proc.c
  plat/yw_plat_verify.c
  service/yw_cfg.c
  service/yw_p2_sup.c
  scenario/yw_sc_p2.c
  scenario/yw_sc_p2_proxy.c
)
target_include_directories(yiwei_tools_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/proto"
)
target_link_libraries(yiwei_tools_core PUBLIC dm_static dm_yyjson)
yw_apply_strict_flags(yiwei_tools_core)
if(APPLE)
  target_link_libraries(yiwei_tools_core PUBLIC "-framework CoreFoundation" "-framework Security")
elseif(WIN32)
  target_link_libraries(yiwei_tools_core PUBLIC advapi32 bcrypt wintrust)
else()
  target_link_libraries(yiwei_tools_core PUBLIC m pthread)
endif()

# ---- 独立小工具轻量守护进程 yiwei_tools_d（跨平台/单测薄封装） ----
add_executable(yiwei_tools_d
  tools_daemon.c
)
target_link_libraries(yiwei_tools_d PRIVATE yiwei_tools_core)
yw_apply_strict_flags(yiwei_tools_d)
