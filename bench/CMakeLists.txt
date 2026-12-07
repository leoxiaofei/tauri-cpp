add_executable(tauri_bench bench_ipc.cpp)
target_link_libraries(tauri_bench PRIVATE tauri)
target_include_directories(tauri_bench PRIVATE "${PROJECT_SOURCE_DIR}/include")
