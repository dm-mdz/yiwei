# ============================================================================
# shell/linux/ibus/ — 原生极薄 IBus 引擎 ibus-engine-yiwei 与纯 C 键码单测
# 硬红线：0 链 dm_static / libuv / librime，仅链 yw_linux_shell_core 与 ibus-1.0。
# ============================================================================

add_library(yw_ibus_key STATIC
  "${CMAKE_CURRENT_SOURCE_DIR}/yw_ibus_key.c"
)

target_include_directories(yw_ibus_key PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(yw_ibus_key PUBLIC
  yw_linux_shell_core
)

set_target_properties(yw_ibus_key PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  POSITION_INDEPENDENT_CODE ON
)
yw_apply_strict_flags(yw_ibus_key)

# ---- 纯 C11 键码/状态机/语音去重单测（0 IBus 头文件依赖，始终构建并注册 ctest） ----
add_executable(test_ibus_key
  "${CMAKE_CURRENT_SOURCE_DIR}/test_ibus_key.c"
)

target_link_libraries(test_ibus_key PRIVATE
  yw_ibus_key
)

set_target_properties(test_ibus_key PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
)
yw_apply_strict_flags(test_ibus_key)

if(YW_BUILD_TESTS)
  add_test(NAME test_ibus_key COMMAND test_ibus_key)
endif()

# ---- 原生极薄 IBus 引擎（条件探测 ibus-1.0，零重库泄露） ----
if(UNIX AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(YW_IBUS QUIET IMPORTED_TARGET ibus-1.0)
  endif()
  if(YW_IBUS_FOUND)
    add_executable(ibus-engine-yiwei
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_ibus_engine.c"
      "${CMAKE_CURRENT_SOURCE_DIR}/yw_ibus_main.c"
    )
    target_include_directories(ibus-engine-yiwei SYSTEM PRIVATE
      ${YW_IBUS_INCLUDE_DIRS}
    )
    target_compile_definitions(ibus-engine-yiwei PRIVATE
      _POSIX_C_SOURCE=200809L
    )
    target_link_libraries(ibus-engine-yiwei PRIVATE
      yw_ibus_key
      PkgConfig::YW_IBUS
    )
    set_target_properties(ibus-engine-yiwei PROPERTIES
      C_STANDARD 11
      C_STANDARD_REQUIRED ON
    )
    yw_apply_strict_flags(ibus-engine-yiwei)
  else()
    message(STATUS "ibus-1.0 not found; built yw_ibus_key and test_ibus_key only (ibus-engine-yiwei skipped)")
  endif()
endif()
