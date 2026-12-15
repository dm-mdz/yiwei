# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

project(Yiwei_C
  VERSION 0.2.0
  DESCRIPTION "Yiwei_C - Cross-platform minimal Chinese IME & offline voice daemon"
  LANGUAGES C CXX)

if(APPLE)
  enable_language(OBJC)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

option(YW_ENABLE_ASAN "Enable AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(YW_BUILD_IME_DAEMON "Build yiwei_d IME daemon (requires librime)" ON)
option(YW_BUILD_TESTS "Build Yiwei_C CTest suite" ON)
option(YW_BUILD_SHELL "Build thin OS shells under shell/" ON)
set(DM_ROOT "" CACHE PATH "Path to DM v3.5.0+ repository root (https://github.com/dm-mdz/dm)")

# ---- Probe DM_ROOT: -DDM_ROOT -> ENV{DM_ROOT} -> sibling ../DM, ../dm, ../DM_simple ----
if(NOT DM_ROOT)
  if(DEFINED ENV{DM_ROOT} AND NOT "$ENV{DM_ROOT}" STREQUAL "")
    set(DM_ROOT "$ENV{DM_ROOT}")
  else()
    foreach(_yw_dm_name DM dm DM_simple)
      get_filename_component(_yw_default_dm
        "${CMAKE_CURRENT_SOURCE_DIR}/../${_yw_dm_name}" ABSOLUTE)
      if(EXISTS "${_yw_default_dm}/public/CMakeLists.txt")
        set(DM_ROOT "${_yw_default_dm}")
        break()
      endif()
    endforeach()
  endif()
endif()

if(NOT DM_ROOT OR NOT EXISTS "${DM_ROOT}/public/CMakeLists.txt")
  message(FATAL_ERROR
    "DM v3.5.0+ root not found. Pass -DDM_ROOT=<path>, set DM_ROOT env var, "
    "or clone https://github.com/dm-mdz/dm (--recursive) as a sibling directory (../DM or ../dm).")
endif()

# ---- Preset DM v3.5.0+ switches (zero modification to upstream DM) ----
set(DM_BUILD_MAIN        OFF CACHE BOOL "" FORCE)
set(DM_BUILD_TESTS       OFF CACHE BOOL "" FORCE)
set(DM_BUILD_PLUG        ON  CACHE BOOL "" FORCE)
set(DM_BUILD_CMDDM       OFF CACHE BOOL "" FORCE)
set(DM_ENABLE_PROTO_IPC  ON  CACHE BOOL "" FORCE)
set(DM_ENABLE_FS_TOOLS   ON  CACHE BOOL "" FORCE)
set(DM_ENABLE_SYS_SCENE  ON  CACHE BOOL "" FORCE)
set(DM_ENABLE_PROTO_TCP  OFF CACHE BOOL "" FORCE)
set(DM_ENABLE_PROTO_UDP  OFF CACHE BOOL "" FORCE)
set(DM_ENABLE_TLS        OFF CACHE BOOL "" FORCE)
set(DM_ENABLE_MOD        OFF CACHE BOOL "" FORCE)
set(DM_ENABLE_GATHER     OFF CACHE BOOL "" FORCE)
set(DM_EXT_HTTP          OFF CACHE BOOL "" FORCE)
set(DM_EXT_SQLITE        OFF CACHE BOOL "" FORCE)
set(DM_EXT_JSON          ON  CACHE BOOL "" FORCE)
set(DM_EXT_CRYPTO        ON  CACHE BOOL "" FORCE)
set(DM_EXT_PROC          OFF CACHE BOOL "" FORCE)

if(YW_ENABLE_ASAN AND NOT MSVC)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

if(MSVC)
  set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} /utf-8 /experimental:c11atomics /wd4200")
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /utf-8 /wd4200")
else()
  get_filename_component(_yw_dm_root_real "${DM_ROOT}" REALPATH)
  add_compile_options(
    "-ffile-prefix-map=${CMAKE_SOURCE_DIR}=Yiwei_C"
    "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build"
    "-ffile-prefix-map=${DM_ROOT}=DM"
    "-ffile-prefix-map=${_yw_dm_root_real}=DM"
  )
endif()

add_subdirectory("${DM_ROOT}/public" "${CMAKE_BINARY_DIR}/dm_build" EXCLUDE_FROM_ALL)

# ---- Single source of truth for Yiwei_C version macros across C/CXX/OBJC/RC targets ----
add_compile_definitions(
  YW_VERSION_STR="${PROJECT_VERSION}"
  YW_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
  YW_VERSION_MINOR=${PROJECT_VERSION_MINOR}
  YW_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)

if(NOT TARGET dm_yyjson)
  message(FATAL_ERROR
    "DM target 'dm_yyjson' not found. Yiwei_C requires DM v3.5.0+ "
    "(https://github.com/dm-mdz/dm) with DM_EXT_JSON=ON and "
    "public/ext/third_party/yyjson present.")
endif()
if(NOT TARGET dm_monocypher)
  message(FATAL_ERROR
    "DM target 'dm_monocypher' not found. Yiwei_C requires DM v3.5.0+ "
    "(https://github.com/dm-mdz/dm) with DM_EXT_CRYPTO=ON and "
    "public/ext/third_party/monocypher present.")
endif()

# ---- Strict compiler warning helper for Yiwei_C own targets ----
function(yw_apply_strict_flags target_name)
  if(MSVC)
    target_compile_options(${target_name} PRIVATE /W4 /WX /utf-8 /wd4200 /wd4127
      $<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics>)
    target_compile_definitions(${target_name} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target_name} PRIVATE -Wall -Wextra -Werror)
  endif()
endfunction()

# ---- Third-party MIT-0 / Unlicense miniaudio (isolated compilation unit, no own -Werror) ----
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/public/third/miniaudio/yw_miniaudio_impl.c")
  add_library(yw_miniaudio STATIC EXCLUDE_FROM_ALL
    "${CMAKE_CURRENT_SOURCE_DIR}/public/third/miniaudio/yw_miniaudio_impl.c")
  target_include_directories(yw_miniaudio SYSTEM PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/public/third/miniaudio")
  if(APPLE)
    target_link_libraries(yw_miniaudio PUBLIC
      "-framework CoreAudio"
      "-framework AudioToolbox"
      "-framework CoreFoundation")
  elseif(UNIX)
    target_link_libraries(yw_miniaudio PUBLIC dl pthread m)
  endif()
  set(YW_HAVE_MINIAUDIO ON)
endif()

# ---- Third-party Apache-2.0 sherpa-onnx C-API (external SDK cache, optional for cross-builds) ----
set(YW_SHERPA_ROOT "" CACHE PATH "Path to sherpa-onnx C-API SDK root (include/ and lib/)")
if(NOT YW_SHERPA_ROOT)
  if(DEFINED ENV{YW_SHERPA_ROOT} AND NOT "$ENV{YW_SHERPA_ROOT}" STREQUAL "")
    set(YW_SHERPA_ROOT "$ENV{YW_SHERPA_ROOT}")
  elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/public/third/sherpa-onnx/include/sherpa-onnx/c-api/c-api.h")
    set(YW_SHERPA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/public/third/sherpa-onnx")
  endif()
endif()

if(YW_SHERPA_ROOT AND EXISTS "${YW_SHERPA_ROOT}/include/sherpa-onnx/c-api/c-api.h")
  find_library(YW_SHERPA_C_API_LIBRARY
    NAMES sherpa-onnx-c-api libsherpa-onnx-c-api
    PATHS "${YW_SHERPA_ROOT}/lib"
    NO_DEFAULT_PATH)
  if(YW_SHERPA_C_API_LIBRARY)
    add_library(yw_sherpa_onnx UNKNOWN IMPORTED GLOBAL)
    set_target_properties(yw_sherpa_onnx PROPERTIES
      IMPORTED_LOCATION "${YW_SHERPA_C_API_LIBRARY}"
      INTERFACE_INCLUDE_DIRECTORIES "${YW_SHERPA_ROOT}/include"
      INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${YW_SHERPA_ROOT}/include")
    if(APPLE AND EXISTS "${YW_SHERPA_ROOT}/lib/libonnxruntime.dylib")
      add_library(yw_onnxruntime UNKNOWN IMPORTED GLOBAL)
      set_target_properties(yw_onnxruntime PROPERTIES
        IMPORTED_LOCATION "${YW_SHERPA_ROOT}/lib/libonnxruntime.dylib")
      set_property(TARGET yw_sherpa_onnx APPEND PROPERTY
        INTERFACE_LINK_LIBRARIES yw_onnxruntime)
    elseif(UNIX AND NOT APPLE AND EXISTS "${YW_SHERPA_ROOT}/lib/libonnxruntime.so")
      add_library(yw_onnxruntime UNKNOWN IMPORTED GLOBAL)
      set_target_properties(yw_onnxruntime PROPERTIES
        IMPORTED_LOCATION "${YW_SHERPA_ROOT}/lib/libonnxruntime.so")
      set_property(TARGET yw_sherpa_onnx APPEND PROPERTY
        INTERFACE_LINK_LIBRARIES yw_onnxruntime)
    endif()
    set(YW_HAVE_SHERPA_ONNX ON)
    message(STATUS "Yiwei_C: sherpa-onnx enabled (${YW_SHERPA_ROOT})")
  endif()
endif()

# ---- Third-party BSD-3 librime & Apache-2.0 compact Rime data (only for yiwei_d) ----
if(YW_BUILD_IME_DAEMON)
  set(YW_RIME_ROOT "" CACHE PATH
    "Path to librime dist directory (include/ and lib/)")

  # Probe order: -DYW_RIME_ROOT -> ENV{YW_RIME_ROOT} -> local public/third/librime/dist (if lib present) -> Homebrew -> system
  set(_yw_rime_root "${YW_RIME_ROOT}")
  if(NOT _yw_rime_root)
    if(DEFINED ENV{YW_RIME_ROOT} AND NOT "$ENV{YW_RIME_ROOT}" STREQUAL "")
      set(_yw_rime_root "$ENV{YW_RIME_ROOT}")
    else()
      set(_yw_local_rime "${CMAKE_CURRENT_SOURCE_DIR}/public/third/librime/dist")
      if(EXISTS "${_yw_local_rime}/lib/librime.1.dylib"
         OR EXISTS "${_yw_local_rime}/lib/librime.dylib"
         OR EXISTS "${_yw_local_rime}/lib/librime.so"
         OR EXISTS "${_yw_local_rime}/lib/librime.so.1"
         OR EXISTS "${_yw_local_rime}/lib/rime.lib"
         OR EXISTS "${_yw_local_rime}/lib/librime.lib")
        set(_yw_rime_root "${_yw_local_rime}")
      else()
        foreach(_yw_brew_rime /opt/homebrew/opt/librime /usr/local/opt/librime)
          if(IS_DIRECTORY "${_yw_brew_rime}/lib")
            set(_yw_rime_root "${_yw_brew_rime}")
            break()
          endif()
        endforeach()
      endif()
    endif()
  endif()

  if(_yw_rime_root)
    find_path(YW_RIME_INCLUDE_DIR
      NAMES rime_api.h
      PATHS "${_yw_rime_root}/include"
      NO_DEFAULT_PATH)
  endif()
  if(NOT YW_RIME_INCLUDE_DIR)
    find_path(YW_RIME_INCLUDE_DIR
      NAMES rime_api.h
      HINTS /opt/homebrew/opt/librime/include /usr/local/opt/librime/include)
  endif()
  if(NOT YW_RIME_INCLUDE_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/public/third/librime/dist/include/rime_api.h")
    set(YW_RIME_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/public/third/librime/dist/include"
      CACHE PATH "librime include directory" FORCE)
  endif()

  if(APPLE AND _yw_rime_root AND EXISTS "${_yw_rime_root}/lib/librime.1.dylib")
    set(YW_RIME_LIBRARY "${_yw_rime_root}/lib/librime.1.dylib" CACHE FILEPATH "librime shared library")
    set(YW_RIME_LIB_DIR "${_yw_rime_root}/lib")
  else()
    if(_yw_rime_root)
      find_library(YW_RIME_LIBRARY
        NAMES rime rime.1 librime
        PATHS "${_yw_rime_root}/lib"
        NO_DEFAULT_PATH)
    endif()
    if(NOT YW_RIME_LIBRARY)
      find_library(YW_RIME_LIBRARY
        NAMES rime rime.1 librime
        HINTS /opt/homebrew/opt/librime/lib /usr/local/opt/librime/lib)
    endif()
    if(YW_RIME_LIBRARY)
      get_filename_component(YW_RIME_LIB_DIR "${YW_RIME_LIBRARY}" DIRECTORY)
    endif()
  endif()

  if(YW_RIME_INCLUDE_DIR AND YW_RIME_LIBRARY)
    add_library(yw_librime UNKNOWN IMPORTED GLOBAL)
    set_target_properties(yw_librime PROPERTIES
      IMPORTED_LOCATION "${YW_RIME_LIBRARY}"
      INTERFACE_INCLUDE_DIRECTORIES "${YW_RIME_INCLUDE_DIR}")
    set(YW_HAVE_LIBRIME ON)
    message(STATUS "Yiwei_C: librime enabled (${YW_RIME_LIBRARY})")
  else()
    message(FATAL_ERROR
      "librime (BSD-3) not found.\n"
      "Provide librime for your platform:\n"
      "  - macOS:   brew install librime, or download an official release from "
      "https://github.com/rime/librime/releases and pass -DYW_RIME_ROOT=<dist_dir> (or set YW_RIME_ROOT).\n"
      "  - Windows: download an official Windows release from "
      "https://github.com/rime/librime/releases and pass -DYW_RIME_ROOT=<dist_dir> (containing include/ and lib/).\n"
      "  - Linux:   install librime development package (e.g. sudo apt install librime-dev "
      "or sudo dnf install librime-devel) or pass -DYW_RIME_ROOT=<prefix>.")
  endif()

  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  set(YW_RIME_DATA_DIR "${CMAKE_BINARY_DIR}/data/rime")
  add_custom_command(
    OUTPUT "${YW_RIME_DATA_DIR}/yiwei.dict.yaml"
           "${YW_RIME_DATA_DIR}/yiwei.schema.yaml"
           "${YW_RIME_DATA_DIR}/default.yaml"
           "${YW_RIME_DATA_DIR}/pinyin_simp.dict.yaml"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_compact_dict.py"
            --out "${YW_RIME_DATA_DIR}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_compact_dict.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/data/rime/default.yaml"
            "${CMAKE_CURRENT_SOURCE_DIR}/data/rime/yiwei.schema.yaml"
            "${CMAKE_CURRENT_SOURCE_DIR}/public/third/rime-pinyin-simp/pinyin_simp.dict.yaml"
    COMMENT "Staging Apache-2.0 compact Rime data into ${YW_RIME_DATA_DIR}"
    VERBATIM)
  add_custom_target(yw_rime_data ALL
    DEPENDS "${YW_RIME_DATA_DIR}/yiwei.dict.yaml")
endif()

# ---- Modular subdirectories (M-01: W2 daemon & W3 shells never collide on root CMake) ----
if(YW_BUILD_TESTS)
  enable_testing()
endif()

add_subdirectory(src)

if(YW_BUILD_SHELL)
  add_subdirectory(shell)
endif()

if(YW_BUILD_TESTS)
  add_subdirectory(test)
endif()
