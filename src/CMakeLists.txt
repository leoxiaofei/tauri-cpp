set(TAURI_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${TAURI_GENERATED_DIR}")

set(TAURI_JS_CORE "${PROJECT_SOURCE_DIR}/js/core.js")
set(TAURI_JS_API "${PROJECT_SOURCE_DIR}/js/api.js")

add_custom_command(
  OUTPUT "${TAURI_GENERATED_DIR}/scripts.generated.hpp"
  COMMAND
    ${CMAKE_COMMAND} "-DJS_CORE=${TAURI_JS_CORE}" "-DJS_API=${TAURI_JS_API}"
    "-DOUT=${TAURI_GENERATED_DIR}/scripts.generated.hpp" -P
    "${PROJECT_SOURCE_DIR}/cmake/EmbedScripts.cmake"
  DEPENDS "${TAURI_JS_CORE}" "${TAURI_JS_API}"
          "${PROJECT_SOURCE_DIR}/cmake/EmbedScripts.cmake"
  COMMENT "Embedding JavaScript shims"
  VERBATIM)

set(TAURI_CORE_SOURCES
    core/json.cpp
    core/log.cpp
    core/async.cpp
    core/config.cpp
    core/event.cpp
    core/ipc.cpp
    core/assets.cpp
    core/manager.cpp
    core/app.cpp
    core/window.cpp
    core/webview.cpp
    core/webview_window.cpp
    core/scripts.cpp
    core/blake2b.cpp
    core/minisign.cpp
    core/http.cpp
    core/updater.cpp
    core/menu.cpp
    core/capabilities.cpp
    core/tray.cpp
    core/system.cpp
    plugins/util.cpp
    plugins/fs.cpp
    plugins/dialog.cpp
    plugins/clipboard.cpp
    plugins/shell.cpp
    plugins/updater.cpp)

if(WIN32)
  set(TAURI_PLATFORM_SOURCES runtime/win32/runtime.cpp runtime/win32/ui.cpp
                              core/path_win32.cpp)
  set(TAURI_RUNTIME_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/win32")
elseif(APPLE)
  set(TAURI_PLATFORM_SOURCES runtime/macos/runtime.mm core/path_posix.cpp)
  set(TAURI_RUNTIME_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/macos")
elseif(UNIX)
  set(TAURI_PLATFORM_SOURCES runtime/linux/runtime.cpp runtime/linux/ui.cpp
                              core/path_posix.cpp)
  set(TAURI_RUNTIME_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/linux")
else()
  message(FATAL_ERROR "Unsupported platform for the tauri-cpp runtime")
endif()

add_library(tauri STATIC ${TAURI_CORE_SOURCES} ${TAURI_PLATFORM_SOURCES}
                         "${TAURI_GENERATED_DIR}/scripts.generated.hpp")

add_library(tauri::tauri ALIAS tauri)

target_include_directories(
  tauri PUBLIC "${PROJECT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/runtime"
          "${TAURI_RUNTIME_INCLUDE}" "${TAURI_GENERATED_DIR}")

target_link_libraries(tauri PUBLIC tauri_yyjson spdlog::spdlog tauri_asio tauri_expected
                                tauri_ed25519)
target_compile_features(tauri PUBLIC cxx_std_17)

if(MSVC)
  # TAURI_COMMAND and friends rely on the conforming preprocessor (argument
  # counting over parenthesized tuples); consumers of the headers need it too.
  target_compile_options(tauri PUBLIC /Zc:preprocessor)
endif()

if(WIN32)
  target_compile_definitions(tauri PUBLIC TAURI_PLATFORM_WINDOWS=1
                                   PRIVATE TAURI_CPP_VERSION="${PROJECT_VERSION}")
  target_link_libraries(
    tauri PRIVATE tauri_webview2 comctl32 shlwapi shell32 user32 gdi32 ole32 oleaut32 uuid
                  dwmapi uxtheme advapi32 version winhttp)
  set_target_properties(tauri PROPERTIES OUTPUT_NAME tauri)
elseif(APPLE)
  target_compile_definitions(tauri PUBLIC TAURI_PLATFORM_WINDOWS=0
                                    PRIVATE TAURI_CPP_VERSION="${PROJECT_VERSION}")
  target_link_libraries(tauri PRIVATE "-framework Cocoa" "-framework WebKit"
                                      "-framework QuartzCore" "-framework UniformTypeIdentifiers" "-framework Carbon")
  set_source_files_properties(runtime/macos/runtime.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  set_target_properties(tauri PROPERTIES OUTPUT_NAME tauri)
else()
  target_compile_definitions(tauri PUBLIC TAURI_PLATFORM_WINDOWS=0
                                    PRIVATE TAURI_CPP_VERSION="${PROJECT_VERSION}")
  # The updater needs libcurl. A host project that already provides a
  # `CURL::libcurl` target (for example one that builds curl itself) is reused
  # as is, so the program links a single copy; otherwise the system library.
  if(NOT TARGET CURL::libcurl)
    find_package(CURL REQUIRED)
  endif()
  target_link_libraries(tauri PRIVATE PkgConfig::GTK3 PkgConfig::WEBKITGTK CURL::libcurl)

  # Optional X11 backend: enables system-wide shortcuts on X11 sessions.
  pkg_check_modules(X11 IMPORTED_TARGET x11)
  if(X11_FOUND)
    target_link_libraries(tauri PRIVATE PkgConfig::X11)
    target_compile_definitions(tauri PRIVATE TAURI_HAS_X11=1)
    message(STATUS "  X11 shortcuts   : enabled")
  else()
    message(STATUS "  X11 shortcuts   : disabled (libx11 not found)")
  endif()

  # Optional AppIndicator backend: lets the tray icon work on Wayland.
  pkg_check_modules(APPINDICATOR IMPORTED_TARGET ayatana-appindicator3-0.1)
  if(NOT APPINDICATOR_FOUND)
    pkg_check_modules(APPINDICATOR IMPORTED_TARGET libayatana-appindicator3-0.1)
  endif()
  if(APPINDICATOR_FOUND)
    target_link_libraries(tauri PRIVATE PkgConfig::APPINDICATOR)
    target_compile_definitions(tauri PRIVATE TAURI_HAS_APPINDICATOR=1)
    message(STATUS "  AppIndicator    : enabled")
  else()
    message(STATUS "  AppIndicator    : disabled (GtkStatusIcon fallback)")
  endif()
  set_target_properties(tauri PROPERTIES OUTPUT_NAME tauri)
endif()













