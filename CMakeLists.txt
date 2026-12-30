cmake_minimum_required(VERSION 3.20...4.5)

set(_waveduct_default_modules OFF)
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.5")
  set(_waveduct_default_modules ON)
endif()

option(WAVEDUCT_BUILD_MODULES    "Build C++26 module target (waveduct::waveduct); requires CMake >= 4.5" ${_waveduct_default_modules})
option(WAVEDUCT_BUILD_HEADERS    "Expose C++23 header-only target (waveduct::headers)" ON)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  if(WAVEDUCT_BUILD_MODULES)
    set(CMAKE_CXX_STANDARD 26)
    set(CMAKE_CXX_MODULE_STD ON)
  else()
    set(CMAKE_CXX_STANDARD 23)
  endif()
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

  if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type (Debug, Release, RelWithDebInfo)" FORCE)
  endif()
endif()

project(waveduct
  VERSION 0.3.3
  DESCRIPTION "Zero-allocation static SESE dataflow boards, domain-typed hardware registers, and deterministic multi-lane scheduling (C++26 Modules & C++23 Headers / Zephyr Module)"
  HOMEPAGE_URL "https://github.com/razortail-qzxvk/waveduct"
  LANGUAGES CXX
)

option(WAVEDUCT_BUILD_TESTS       "Build waveduct test suite" ${PROJECT_IS_TOP_LEVEL})
option(WAVEDUCT_BUILD_EXAMPLES    "Build waveduct C++26 module example executables" ${PROJECT_IS_TOP_LEVEL})
option(WAVEDUCT_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(WAVEDUCT_ENABLE_LTO        "Enable ThinLTO (ignored when sanitizers are enabled)" OFF)
option(WAVEDUCT_NO_EXCEPTIONS     "Compile with -fno-exceptions and -fno-rtti" OFF)

# ============================================================================
# Track 1: C++23 Header-Only Library Target (`waveduct::headers`)
# Compatible with GCC 14.3+ and Clang 19+ (CMake >= 3.20; Zephyr uses `zephyr/`).
# ============================================================================

if(WAVEDUCT_BUILD_HEADERS)
  add_library(waveduct_headers INTERFACE)
  add_library(waveduct::headers ALIAS waveduct_headers)

  target_include_directories(waveduct_headers INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  )
  target_compile_features(waveduct_headers INTERFACE cxx_std_23)
endif()

# ============================================================================
# Track 2: Primary C++26 Module Library Target (`waveduct::waveduct`)
# Exports `waveduct` as well as standalone `shift_register`, `triple_buffer`,
# and `cooldown_arbiter` (requires CMake >= 4.5 and Clang/LLVM 23+).
# ============================================================================

if(WAVEDUCT_BUILD_MODULES)
  if(CMAKE_VERSION VERSION_LESS "4.5")
    message(FATAL_ERROR "WAVEDUCT_BUILD_MODULES=ON requires CMake >= 4.5 (or pass -DWAVEDUCT_BUILD_MODULES=OFF for C++23 header-only usage).")
  endif()

  add_library(waveduct)
  add_library(waveduct::waveduct ALIAS waveduct)

  target_compile_features(waveduct PUBLIC cxx_std_26)
  set_target_properties(waveduct PROPERTIES
    CXX_MODULE_STD ON
    CXX_EXTENSIONS OFF
  )

  target_sources(waveduct
    PUBLIC
      FILE_SET CXX_MODULES
      BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/src"
      FILES
        src/shift_register.cppm
        src/triple_buffer.cppm
        src/cooldown_arbiter.cppm
        src/extra.cppm
        src/then.cppm
        src/route.cppm
        src/when.cppm
        src/to.cppm
        src/eval.cppm
        src/super.cppm
        src/waveduct.cppm
  )
endif()

# ============================================================================
# Top-Level Build Hygiene (Warnings, Sanitizers, LTO, Freestanding-Style Flags)
# ============================================================================

add_library(waveduct_build_flags INTERFACE)

if(PROJECT_IS_TOP_LEVEL)
  target_compile_options(waveduct_build_flags INTERFACE
    -Wall -Wextra -Wpedantic
    -Wconversion
    -Wdouble-promotion
    -Wsign-conversion
    -Wformat=2
    -Wundef
    -Wnull-dereference
    -Wcast-align
    -Wcast-qual
    -Wimplicit-fallthrough
    -Wunused
    -fsized-deallocation
    -Wold-style-cast
    -Wnon-virtual-dtor
    -Woverloaded-virtual
    -Wzero-as-null-pointer-constant
    -Wextra-semi
    -Wsuggest-override
    $<$<CXX_COMPILER_ID:Clang>:-Wshadow-all;-Wno-shadow-field-in-constructor;-Wthread-safety>
    $<$<CXX_COMPILER_ID:GNU>:-Wshadow>
  )

  if(WAVEDUCT_NO_EXCEPTIONS)
    target_compile_options(waveduct_build_flags INTERFACE
      -fno-exceptions
      -fno-rtti
    )
  endif()

  if(WAVEDUCT_ENABLE_SANITIZERS)
    target_compile_options(waveduct_build_flags INTERFACE
      -fsanitize=address,undefined
      -fno-omit-frame-pointer
      -O1 -g
    )
    target_link_options(waveduct_build_flags INTERFACE
      -fsanitize=address,undefined
    )
  else()
    if(MINGW)
      target_link_options(waveduct_build_flags INTERFACE
        -static
        -Wl,--gc-sections
      )
    endif()

    if(WAVEDUCT_ENABLE_LTO AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      target_compile_options(waveduct_build_flags INTERFACE -flto=thin)
      target_link_options(waveduct_build_flags INTERFACE
        -flto=thin
        "-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/lto_cache"
      )
    endif()
  endif()

  if(WAVEDUCT_BUILD_MODULES)
    target_link_libraries(waveduct PRIVATE waveduct_build_flags)
  endif()
endif()

# Helper to ensure runtime DLLs (e.g. ASan runtime under llvm-mingw) are found by CTest on Windows.
function(waveduct_register_test test_name target_name)
  add_test(NAME ${test_name} COMMAND $<TARGET_FILE:${target_name}>)
  if(WIN32 AND DEFINED LLVM_MINGW_BIN_DIR AND EXISTS "${LLVM_MINGW_BIN_DIR}")
    set_tests_properties(${test_name} PROPERTIES
      ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${LLVM_MINGW_BIN_DIR}"
    )
  endif()
endfunction()

# ============================================================================
# Tests & Examples
# ============================================================================

if(WAVEDUCT_BUILD_TESTS)
  enable_testing()

  if(WAVEDUCT_BUILD_HEADERS)
    add_executable(waveduct_headers_self_test tests/headers_self_test.cpp)
    target_link_libraries(waveduct_headers_self_test PRIVATE waveduct::headers waveduct_build_flags)
    set_target_properties(waveduct_headers_self_test PROPERTIES
      CXX_STANDARD 23
      CXX_STANDARD_REQUIRED ON
      CXX_EXTENSIONS OFF
    )
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.28")
      set_target_properties(waveduct_headers_self_test PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    endif()
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.5")
      set_target_properties(waveduct_headers_self_test PROPERTIES CXX_MODULE_STD OFF)
    endif()
    waveduct_register_test(waveduct.headers_self_test waveduct_headers_self_test)
  endif()

  if(WAVEDUCT_BUILD_MODULES)
    add_executable(waveduct_standalone_registers_test tests/standalone_registers_test.cpp)
    target_link_libraries(waveduct_standalone_registers_test PRIVATE waveduct::waveduct waveduct_build_flags)
    waveduct_register_test(waveduct.standalone_registers_test waveduct_standalone_registers_test)

    add_executable(waveduct_self_test tests/self_test.cpp)
    target_link_libraries(waveduct_self_test PRIVATE waveduct::waveduct waveduct_build_flags)
    waveduct_register_test(waveduct.self_test waveduct_self_test)
  endif()
endif()

if(WAVEDUCT_BUILD_EXAMPLES AND WAVEDUCT_BUILD_MODULES)
  add_executable(waveduct_example_heterogeneous_board examples/heterogeneous_board.cpp)
  target_link_libraries(waveduct_example_heterogeneous_board PRIVATE waveduct::waveduct waveduct_build_flags)

  add_executable(waveduct_example_quota_micro_stepping examples/quota_micro_stepping.cpp)
  target_link_libraries(waveduct_example_quota_micro_stepping PRIVATE waveduct::waveduct waveduct_build_flags)

  add_executable(waveduct_example_same_core_dual_track examples/same_core_dual_track.cpp)
  target_link_libraries(waveduct_example_same_core_dual_track PRIVATE waveduct::waveduct waveduct_build_flags)

  if(WAVEDUCT_BUILD_TESTS)
    waveduct_register_test(waveduct.example.heterogeneous_board waveduct_example_heterogeneous_board)
    waveduct_register_test(waveduct.example.quota_micro_stepping waveduct_example_quota_micro_stepping)
    waveduct_register_test(waveduct.example.same_core_dual_track waveduct_example_same_core_dual_track)
  endif()
endif()
