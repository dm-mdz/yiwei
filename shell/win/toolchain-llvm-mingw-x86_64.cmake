# ============================================================================
# llvm-mingw x86_64-w64-mingw32 CMake cross-compilation toolchain file
# ============================================================================

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT DEFINED LLVM_MINGW_BIN)
  if(DEFINED ENV{LLVM_MINGW_BIN} AND NOT "$ENV{LLVM_MINGW_BIN}" STREQUAL "")
    set(LLVM_MINGW_BIN "$ENV{LLVM_MINGW_BIN}")
  else()
    get_filename_component(_yw_mingw_cand
      "${CMAKE_CURRENT_LIST_DIR}/../../../../Toolchains/llvm-mingw/bin" ABSOLUTE)
    if(EXISTS "${_yw_mingw_cand}/x86_64-w64-mingw32-gcc")
      set(LLVM_MINGW_BIN "${_yw_mingw_cand}")
    else()
      find_program(_yw_mingw_gcc x86_64-w64-mingw32-gcc)
      if(_yw_mingw_gcc)
        get_filename_component(LLVM_MINGW_BIN "${_yw_mingw_gcc}" DIRECTORY)
      else()
        message(FATAL_ERROR "llvm-mingw not found: set LLVM_MINGW_BIN or add x86_64-w64-mingw32-gcc to PATH")
      endif()
    endif()
  endif()
endif()

set(CMAKE_C_COMPILER "${LLVM_MINGW_BIN}/x86_64-w64-mingw32-gcc")
set(CMAKE_CXX_COMPILER "${LLVM_MINGW_BIN}/x86_64-w64-mingw32-g++")
set(CMAKE_RC_COMPILER "${LLVM_MINGW_BIN}/x86_64-w64-mingw32-windres")
set(CMAKE_AR "${LLVM_MINGW_BIN}/x86_64-w64-mingw32-ar")
set(CMAKE_RANLIB "${LLVM_MINGW_BIN}/x86_64-w64-mingw32-ranlib")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
