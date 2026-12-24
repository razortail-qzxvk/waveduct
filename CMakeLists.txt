cmake_minimum_required(VERSION 4.5)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
  set(CMAKE_CXX_STANDARD 26)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  set(CMAKE_CXX_MODULE_STD ON)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

  if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type (Debug, Release, RelWithDebInfo)" FORCE)
  endif()
endif()

project(waveduct
  VERSION 0.2.0
  DESCRIPTION "Zero-allocation static SESE dataflow boards, domain-typed hardware registers, and deterministic multi-lane scheduling in C++26"
  HOMEPAGE_URL "https://github.com/razortail-qzxvk/waveduct"
  LANGUAGES CXX
)

option(WAVEDUCT_BUILD_TESTS       "Build waveduct test suite" ${PROJECT_IS_TOP_LEVEL})
option(WAVEDUCT_BUILD_EXAMPLES    "Build waveduct example executables" ${PROJECT_IS_TOP_LEVEL})
option(WAVEDUCT_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(WAVEDUCT_ENABLE_LTO        "Enable ThinLTO (ignored when sanitizers are enabled)" OFF)
option(WAVEDUCT_NO_EXCEPTIONS     "Compile with -fno-exceptions and -fno-rtti" OFF)

# ============================================================================
# Primary C++26 Module Library Target
# Exports `waveduct` as well as standalone `shift_register` and `triple_buffer`.
# ============================================================================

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
      src/extra.cppm
      src/then.cppm
      src/route.cppm
      src/when.cppm
      src/to.cppm
      src/eval.cppm
      src/super.cppm
      src/waveduct.cppm
)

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
    -Wshadow-all
    -Wno-shadow-field-in-constructor
    -Wformat=2
    -Wundef
    -Wnull-dereference
    -Wcast-align
    -Wcast-qual
    -Wimplicit-fallthrough
    -Wunused
    -Wthread-safety
    -fsized-deallocation
    -Wold-style-cast
    -Wnon-virtual-dtor
    -Woverloaded-virtual
    -Wzero-as-null-pointer-constant
    -Wextra-semi
    -Wsuggest-override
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

    if(WAVEDUCT_ENABLE_LTO)
      target_compile_options(waveduct_build_flags INTERFACE -flto=thin)
      target_link_options(waveduct_build_flags INTERFACE
        -flto=thin
        "-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/lto_cache"
      )
    endif()
  endif()

  target_link_libraries(waveduct PRIVATE waveduct_build_flags)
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

  add_executable(waveduct_standalone_registers_test tests/standalone_registers_test.cpp)
  target_link_libraries(waveduct_standalone_registers_test PRIVATE waveduct::waveduct waveduct_build_flags)
  waveduct_register_test(waveduct.standalone_registers_test waveduct_standalone_registers_test)

  add_executable(waveduct_self_test tests/self_test.cpp)
  target_link_libraries(waveduct_self_test PRIVATE waveduct::waveduct waveduct_build_flags)
  waveduct_register_test(waveduct.self_test waveduct_self_test)
endif()

if(WAVEDUCT_BUILD_EXAMPLES)
  add_executable(waveduct_example_heterogeneous_board examples/heterogeneous_board.cpp)
  target_link_libraries(waveduct_example_heterogeneous_board PRIVATE waveduct::waveduct waveduct_build_flags)

  add_executable(waveduct_example_quota_micro_stepping examples/quota_micro_stepping.cpp)
  target_link_libraries(waveduct_example_quota_micro_stepping PRIVATE waveduct::waveduct waveduct_build_flags)

  if(WAVEDUCT_BUILD_TESTS)
    waveduct_register_test(waveduct.example.heterogeneous_board waveduct_example_heterogeneous_board)
    waveduct_register_test(waveduct.example.quota_micro_stepping waveduct_example_quota_micro_stepping)
  endif()
endif()
