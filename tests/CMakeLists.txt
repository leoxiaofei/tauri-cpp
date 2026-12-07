add_executable(tauri_tests test_main.cpp test_json.cpp test_core.cpp test_assets.cpp test_path.cpp)
target_link_libraries(tauri_tests PRIVATE tauri tauri_doctest)
target_include_directories(tauri_tests PRIVATE "${PROJECT_SOURCE_DIR}/include")
# Modern MSVC STL conflicts with doctest's hand rolled <ostream> declarations.
target_compile_definitions(tauri_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)
add_test(NAME tauri_tests COMMAND tauri_tests)

# Optional end-to-end test: creates a real WebView2 window and drives the JS
# bridge. Requires a desktop session and the WebView2 runtime.
option(TAURI_ENABLE_GUI_TESTS "Run the WebView2 end-to-end self test in CTest" OFF)
if(TAURI_ENABLE_GUI_TESTS AND TARGET HelloTauri)
  add_test(
    NAME hello_selftest
    COMMAND $<TARGET_FILE:HelloTauri> --self-test
    WORKING_DIRECTORY $<TARGET_FILE_DIR:HelloTauri>)
  set_tests_properties(hello_selftest PROPERTIES TIMEOUT 60 LABELS "gui")
endif()
