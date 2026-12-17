add_executable(tauri_tests
  test_main.cpp
  test_json.cpp
  test_core.cpp
  test_assets.cpp
  test_path.cpp
  test_plugins.cpp
  test_menu.cpp
  test_updater.cpp
  test_capabilities.cpp
  test_log.cpp)
target_link_libraries(tauri_tests PRIVATE tauri tauri_doctest)
target_include_directories(tauri_tests PRIVATE "${PROJECT_SOURCE_DIR}/include"
                                                   "${PROJECT_SOURCE_DIR}/src")
# Modern MSVC STL conflicts with doctest's hand rolled <ostream> declarations.
target_compile_definitions(
  tauri_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS
                     TAURI_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
add_test(NAME tauri_tests COMMAND tauri_tests)

# Optional end-to-end test: creates a real native window (WebView2 / WKWebView /
# WebKitGTK) and drives the JS bridge. Requires a desktop session; on Linux it
# is wrapped in xvfb-run when available.
option(TAURI_ENABLE_GUI_TESTS "Run the native end-to-end self test in CTest" OFF)
if(TAURI_ENABLE_GUI_TESTS AND TARGET HelloTauri)
  set(_tauri_gui_command $<TARGET_FILE:HelloTauri> --self-test)
  if(UNIX AND NOT APPLE)
    find_program(TAURI_XVFB_RUN xvfb-run)
    if(TAURI_XVFB_RUN)
      set(_tauri_gui_command ${TAURI_XVFB_RUN} -a $<TARGET_FILE:HelloTauri> --self-test)
    else()
      message(STATUS "GUI tests: xvfb-run not found, the test may fail without a display")
    endif()
  endif()
  add_test(
    NAME hello_selftest
    COMMAND ${_tauri_gui_command}
    WORKING_DIRECTORY $<TARGET_FILE_DIR:HelloTauri>)
  set_tests_properties(hello_selftest PROPERTIES TIMEOUT 90 LABELS "gui")
endif()
# Regression test: embedded asset table keys must stay raw paths.
if(TARGET tauri_asset_embed)
  add_test(
    NAME asset_embed_raw_keys
    COMMAND ${CMAKE_COMMAND} -DEMBED_EXE=$<TARGET_FILE:tauri_asset_embed> -P
            "${CMAKE_CURRENT_SOURCE_DIR}/asset_embed_test.cmake")
endif()
