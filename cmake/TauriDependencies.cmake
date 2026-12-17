# Third-party dependencies.
#
# Every dependency is referenced as a git submodule pinned to a release tag
# (see .gitmodules). Run `git submodule update --init --recursive` first.
#
# When tauri-cpp is added to another project with add_subdirectory(), the host
# may already provide some of these libraries. An existing `spdlog::spdlog`,
# `asio::asio` (or `asio`) or `doctest::doctest` target is reused as is, so the
# whole program links a single copy of each and the matching submodule is not
# required.
include_guard(GLOBAL)

set(TAURI_DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

set(TAURI_REQUIRED_DEPS yyjson expected ed25519)
if(NOT TARGET spdlog::spdlog AND NOT TARGET spdlog)
  list(APPEND TAURI_REQUIRED_DEPS spdlog)
endif()
if(NOT TARGET asio::asio AND NOT TARGET asio)
  list(APPEND TAURI_REQUIRED_DEPS asio)
endif()
if(TAURI_BUILD_TESTS AND NOT TARGET doctest::doctest AND NOT TARGET doctest)
  list(APPEND TAURI_REQUIRED_DEPS doctest)
endif()

foreach(dep IN LISTS TAURI_REQUIRED_DEPS)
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
if(TARGET spdlog::spdlog)
  message(STATUS "  spdlog          : reuses the host target spdlog::spdlog")
else()
  set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
  set(SPDLOG_BUILD_EXAMPLE_HO OFF CACHE BOOL "" FORCE)
  set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(SPDLOG_BUILD_TESTS_HO OFF CACHE BOOL "" FORCE)
  set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "" FORCE)
  set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
  set(SPDLOG_USE_STD_FORMAT OFF CACHE BOOL "" FORCE)
  add_subdirectory("${TAURI_DEPS_DIR}/spdlog" "${CMAKE_BINARY_DIR}/_deps/spdlog"
                   EXCLUDE_FROM_ALL)
endif()

# --- asio: standalone asynchronous I/O / thread pool (BSL-1.0) --------------
# The host's asio target is reused when present: its include path, compile
# definitions and system libraries stay under the host's control.
add_library(tauri_asio INTERFACE)
if(TARGET asio::asio)
  target_link_libraries(tauri_asio INTERFACE asio::asio)
  message(STATUS "  asio            : reuses the host target asio::asio")
elseif(TARGET asio)
  target_link_libraries(tauri_asio INTERFACE asio)
  message(STATUS "  asio            : reuses the host target asio")
else()
  target_include_directories(tauri_asio INTERFACE "${TAURI_DEPS_DIR}/asio/asio/include")
  target_compile_definitions(tauri_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED
                                                 ASIO_HAS_STD_ATOMIC)
  if(WIN32)
    target_link_libraries(tauri_asio INTERFACE ws2_32 mswsock)
    target_compile_definitions(tauri_asio INTERFACE _WIN32_WINNT=0x0A00)
  endif()
endif()

# --- tl::expected: C++17 std::expected substitute (CC0-1.0) -----------------
add_library(tauri_expected INTERFACE)
target_include_directories(tauri_expected INTERFACE "${TAURI_DEPS_DIR}/expected/include")

# --- doctest: header-only testing framework (MIT) ---------------------------
add_library(tauri_doctest INTERFACE)
if(TARGET doctest::doctest)
  target_link_libraries(tauri_doctest INTERFACE doctest::doctest)
elseif(TARGET doctest)
  target_link_libraries(tauri_doctest INTERFACE doctest)
else()
  target_include_directories(tauri_doctest INTERFACE "${TAURI_DEPS_DIR}/doctest")
endif()
