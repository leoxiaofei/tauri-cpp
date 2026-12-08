# Third-party dependencies.
#
# Every dependency is referenced as a git submodule pinned to a release tag
# (see .gitmodules). Run `git submodule update --init --recursive` first.
include_guard(GLOBAL)

set(TAURI_DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

foreach(dep yyjson spdlog asio doctest expected ed25519)
  if(NOT EXISTS "${TAURI_DEPS_DIR}/${dep}")
    message(
      FATAL_ERROR
        "Missing third_party/${dep}. Run:\n"
        "  git submodule update --init --recursive")
  endif()
endforeach()

# --- yyjson: fast JSON parser/writer (MIT) ----------------------------------
add_library(tauri_yyjson STATIC "${TAURI_DEPS_DIR}/yyjson/src/yyjson.c")
target_include_directories(tauri_yyjson PUBLIC "${TAURI_DEPS_DIR}/yyjson/src")
set_target_properties(tauri_yyjson PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
if(MSVC)
  target_compile_options(tauri_yyjson PRIVATE /W0)
  target_compile_definitions(tauri_yyjson PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(tauri_yyjson PRIVATE -w)
endif()

# --- ed25519: signature verification for the updater (zlib license) ----------
file(GLOB TAURI_ED25519_SOURCES "${TAURI_DEPS_DIR}/ed25519/src/*.c")
add_library(tauri_ed25519 STATIC ${TAURI_ED25519_SOURCES})
target_include_directories(tauri_ed25519 PUBLIC "${TAURI_DEPS_DIR}/ed25519/src")
set_target_properties(tauri_ed25519 PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
if(MSVC)
  target_compile_options(tauri_ed25519 PRIVATE /W0)
  target_compile_definitions(tauri_ed25519 PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(tauri_ed25519 PRIVATE -w)
endif()

# --- spdlog: fast structured logging (MIT) ----------------------------------
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_EXAMPLE_HO OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS_HO OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "" FORCE)
set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
set(SPDLOG_USE_STD_FORMAT OFF CACHE BOOL "" FORCE)
add_subdirectory("${TAURI_DEPS_DIR}/spdlog" "${CMAKE_BINARY_DIR}/_deps/spdlog"
                 EXCLUDE_FROM_ALL)

# --- asio: standalone asynchronous I/O / thread pool (BSL-1.0) --------------
add_library(tauri_asio INTERFACE)
target_include_directories(tauri_asio INTERFACE "${TAURI_DEPS_DIR}/asio/asio/include")
target_compile_definitions(tauri_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED
                                               ASIO_HAS_STD_ATOMIC)
if(WIN32)
  target_link_libraries(tauri_asio INTERFACE ws2_32 mswsock)
  target_compile_definitions(tauri_asio INTERFACE _WIN32_WINNT=0x0A00)
endif()

# --- tl::expected: C++17 std::expected substitute (CC0-1.0) -----------------
add_library(tauri_expected INTERFACE)
target_include_directories(tauri_expected INTERFACE "${TAURI_DEPS_DIR}/expected/include")

# --- doctest: header-only testing framework (MIT) ---------------------------
add_library(tauri_doctest INTERFACE)
target_include_directories(tauri_doctest INTERFACE "${TAURI_DEPS_DIR}/doctest")

