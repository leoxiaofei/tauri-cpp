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
    core/path.cpp
    core/manager.cpp
    core/app.cpp
    core/window.cpp
    core/webview.cpp
    core/webview_window.cpp
    core/scripts.cpp
    runtime/win32/runtime.cpp)

add_library(tauri STATIC ${TAURI_CORE_SOURCES} "${TAURI_GENERATED_DIR}/scripts.generated.hpp")

add_library(tauri::tauri ALIAS tauri)

target_include_directories(
  tauri PUBLIC "${PROJECT_SOURCE_DIR}/include"
  PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${TAURI_GENERATED_DIR}")

target_link_libraries(
  tauri
  PUBLIC tauri_yyjson spdlog::spdlog tauri_asio tauri_expected
  PRIVATE tauri_webview2 comctl32 shlwapi shell32 user32 gdi32 ole32 oleaut32 uuid
          dwmapi uxtheme advapi32 version)

target_compile_definitions(tauri PUBLIC TAURI_PLATFORM_WINDOWS=1
                                   PRIVATE TAURI_CPP_VERSION="${PROJECT_VERSION}")
target_compile_features(tauri PUBLIC cxx_std_17)

set_target_properties(tauri PROPERTIES OUTPUT_NAME tauri)

