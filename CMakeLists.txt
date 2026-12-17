cmake_minimum_required(VERSION 3.21)

project(
  tauri_cpp
  VERSION 0.1.0
  DESCRIPTION "C++17 reimplementation of the Tauri application framework"
  HOMEPAGE_URL "https://github.com/leoxiaofei/tauri-cpp"
  LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

# Examples, tests and packaging are built by default only when tauri-cpp is the
# top-level project. Added through add_subdirectory(), only the library is built.
option(TAURI_BUILD_TESTS "Build the test suite" ${PROJECT_IS_TOP_LEVEL})
option(TAURI_BUILD_EXAMPLES "Build the example applications" ${PROJECT_IS_TOP_LEVEL})
option(TAURI_BUILD_BENCHMARKS "Build the IPC benchmarks" OFF)
option(TAURI_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(TAURI_ENABLE_PACKAGING "Generate installable packages for the example application"
       ${PROJECT_IS_TOP_LEVEL})

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
  if(TAURI_WARNINGS_AS_ERRORS)
    add_compile_options(/WX)
  endif()
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
  if(TAURI_WARNINGS_AS_ERRORS)
    add_compile_options(-Werror)
  endif()
endif()

if(APPLE)
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 17)
  set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

include(cmake/TauriDependencies.cmake)

if(WIN32)
  include(cmake/WebView2.cmake)
elseif(APPLE)
  message(STATUS "  platform        : macOS (WKWebView)")
elseif(UNIX)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
  pkg_check_modules(WEBKITGTK REQUIRED IMPORTED_TARGET webkit2gtk-4.1)
  message(STATUS "  platform        : Linux (GTK ${GTK3_VERSION}, WebKitGTK ${WEBKITGTK_VERSION})")
else()
  message(FATAL_ERROR "tauri-cpp supports Windows, macOS and Linux")
endif()

add_subdirectory(src)

if(TAURI_BUILD_EXAMPLES)
  add_subdirectory(examples/hello)
endif()

if(TAURI_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(TAURI_BUILD_BENCHMARKS)
  add_subdirectory(bench)
endif()

message(STATUS "tauri-cpp ${PROJECT_VERSION} configured")
message(STATUS "  build type      : ${CMAKE_BUILD_TYPE}")
message(STATUS "  compiler        : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  tests           : ${TAURI_BUILD_TESTS}")
message(STATUS "  examples        : ${TAURI_BUILD_EXAMPLES}")

# Must come after the example install() rules; defines the `package` target.
if(TAURI_ENABLE_PACKAGING AND TAURI_BUILD_EXAMPLES)
  include(TauriPackaging)
endif()
message(STATUS "  benchmarks      : ${TAURI_BUILD_BENCHMARKS}")




