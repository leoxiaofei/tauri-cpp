# WebView2 SDK (Microsoft Edge WebView2).
#
# Microsoft ships the SDK as a NuGet package, not as a git repository, so it
# cannot be referenced as a submodule. It is downloaded at configure time from
# the official NuGet feed and cached inside the build directory. Set
# `TAURI_WEBVIEW2_SDK_DIR` to an already extracted package to build offline.
include_guard(GLOBAL)

if(NOT WIN32)
  message(FATAL_ERROR "tauri-cpp currently implements the Windows runtime only")
endif()

set(TAURI_WEBVIEW2_SDK_VERSION
    "1.0.3351.48"
    CACHE STRING "Microsoft.Web.WebView2 NuGet package version")
set(TAURI_WEBVIEW2_SDK_DIR
    ""
    CACHE PATH "Path to an extracted Microsoft.Web.WebView2 package (optional)")
set(TAURI_WEBVIEW2_NUGET_URL
    "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2"
    CACHE STRING "NuGet package download endpoint")

if(TAURI_WEBVIEW2_SDK_DIR)
  set(TAURI_WEBVIEW2_ROOT "${TAURI_WEBVIEW2_SDK_DIR}")
else()
  set(TAURI_WEBVIEW2_ROOT
      "${CMAKE_BINARY_DIR}/_deps/webview2/${TAURI_WEBVIEW2_SDK_VERSION}")
  if(NOT EXISTS "${TAURI_WEBVIEW2_ROOT}/build/native/include/WebView2.h")
    set(_tauri_wv2_package
        "${CMAKE_BINARY_DIR}/_deps/webview2/webview2-${TAURI_WEBVIEW2_SDK_VERSION}.nupkg")
    message(STATUS "Downloading WebView2 SDK ${TAURI_WEBVIEW2_SDK_VERSION}")
    file(
      DOWNLOAD "${TAURI_WEBVIEW2_NUGET_URL}/${TAURI_WEBVIEW2_SDK_VERSION}"
      "${_tauri_wv2_package}"
      STATUS _tauri_wv2_status
      TLS_VERIFY ON
      SHOW_PROGRESS)
    list(GET _tauri_wv2_status 0 _tauri_wv2_code)
    if(NOT _tauri_wv2_code EQUAL 0)
      list(GET _tauri_wv2_status 1 _tauri_wv2_error)
      message(
        FATAL_ERROR
          "Failed to download the WebView2 SDK (${_tauri_wv2_error}).\n"
          "Download Microsoft.Web.WebView2 ${TAURI_WEBVIEW2_SDK_VERSION} manually,"
          " extract it, and pass -DTAURI_WEBVIEW2_SDK_DIR=<path>.")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${_tauri_wv2_package}" DESTINATION "${TAURI_WEBVIEW2_ROOT}")
  endif()
endif()

set(TAURI_WEBVIEW2_INCLUDE_DIR "${TAURI_WEBVIEW2_ROOT}/build/native/include")

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64")
    set(_tauri_wv2_arch arm64)
  else()
    set(_tauri_wv2_arch x64)
  endif()
else()
  set(_tauri_wv2_arch x86)
endif()

set(TAURI_WEBVIEW2_LOADER_LIB
    "${TAURI_WEBVIEW2_ROOT}/build/native/${_tauri_wv2_arch}/WebView2LoaderStatic.lib")
if(NOT EXISTS "${TAURI_WEBVIEW2_LOADER_LIB}")
  message(FATAL_ERROR "WebView2 static loader not found: ${TAURI_WEBVIEW2_LOADER_LIB}")
endif()

add_library(tauri_webview2 INTERFACE)
target_include_directories(tauri_webview2 INTERFACE "${TAURI_WEBVIEW2_INCLUDE_DIR}")
target_link_libraries(tauri_webview2 INTERFACE "${TAURI_WEBVIEW2_LOADER_LIB}" version
                      shlwapi ole32 oleaut32 uuid)
target_compile_definitions(tauri_webview2 INTERFACE WEBVIEW2_USE_STATIC_LOADER)

message(STATUS "  WebView2 SDK    : ${TAURI_WEBVIEW2_SDK_VERSION} (${_tauri_wv2_arch})")
