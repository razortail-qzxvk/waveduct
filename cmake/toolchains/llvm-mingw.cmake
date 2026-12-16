# Portable CMake Toolchain File for llvm-mingw (Windows x86_64 UCRT, Clang/LLVM 23+)
# https://github.com/mstorsjo/llvm-mingw
#
# Discovery order for the llvm-mingw installation prefix:
#   1. CMake cache/CLI variable: -DWAVEDUCT_LLVM_MINGW_ROOT=<path>
#   2. Environment variable:     LLVM_MINGW_ROOT=<path>
#   3. `clang++.exe` on PATH

set(_waveduct_tc_root "")

if(DEFINED WAVEDUCT_LLVM_MINGW_ROOT AND NOT "${WAVEDUCT_LLVM_MINGW_ROOT}" STREQUAL "")
  file(TO_CMAKE_PATH "${WAVEDUCT_LLVM_MINGW_ROOT}" _waveduct_tc_root)
elseif(DEFINED ENV{LLVM_MINGW_ROOT} AND NOT "$ENV{LLVM_MINGW_ROOT}" STREQUAL "")
  file(TO_CMAKE_PATH "$ENV{LLVM_MINGW_ROOT}" _waveduct_tc_root)
else()
  find_program(_waveduct_clangxx NAMES clang++.exe clang++)
  if(_waveduct_clangxx)
    get_filename_component(_waveduct_bin_dir "${_waveduct_clangxx}" DIRECTORY)
    get_filename_component(_waveduct_tc_root "${_waveduct_bin_dir}" DIRECTORY)
  endif()
  unset(_waveduct_clangxx CACHE)
endif()

if("${_waveduct_tc_root}" STREQUAL "" OR NOT EXISTS "${_waveduct_tc_root}/bin/clang++.exe")
  message(FATAL_ERROR
    "Could not locate llvm-mingw toolchain.\n"
    "Set the LLVM_MINGW_ROOT environment variable or pass -DWAVEDUCT_LLVM_MINGW_ROOT=<path/to/llvm-mingw>."
  )
endif()

set(CMAKE_C_COMPILER   "${_waveduct_tc_root}/bin/clang.exe")
set(CMAKE_CXX_COMPILER "${_waveduct_tc_root}/bin/clang++.exe")
set(CMAKE_RC_COMPILER  "${_waveduct_tc_root}/bin/llvm-rc.exe")

# Isolate header/library search paths to llvm-mingw while allowing host build tools
# (Ninja, CMake) to resolve from system PATH.
set(CMAKE_FIND_ROOT_PATH "${_waveduct_tc_root}" "${_waveduct_tc_root}/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(LLVM_MINGW_BIN_DIR "${_waveduct_tc_root}/bin" CACHE PATH "llvm-mingw bin directory for runtime DLL discovery")

unset(_waveduct_bin_dir)
unset(_waveduct_tc_root)
