add_executable(HelloTauri src/main.cpp)
target_link_libraries(HelloTauri PRIVATE tauri)

include(EmbedAssets)

option(TAURI_HELLO_EMBED_ASSETS "Embed the HelloTauri frontend into the executable" ON)
if(TAURI_HELLO_EMBED_ASSETS)
  tauri_embed_assets(
    HelloTauri
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/frontend"
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/hello_assets.cpp"
    CONFIG "${CMAKE_CURRENT_SOURCE_DIR}/tauri.conf.json")
  target_compile_definitions(HelloTauri PRIVATE TAURI_HELLO_EMBEDDED_ASSETS=1)
endif()

add_custom_command(
  TARGET HelloTauri POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/frontend"
          "$<TARGET_FILE_DIR:HelloTauri>/frontend"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/tauri.conf.json"
          "$<TARGET_FILE_DIR:HelloTauri>/tauri.conf.json"
  COMMENT "Staging the HelloTauri frontend")
# Install rules collected by CPack (see cmake/TauriPackaging.cmake).
if(TAURI_ENABLE_PACKAGING)
  if(APPLE)
    install(TARGETS HelloTauri RUNTIME DESTINATION "HelloTauri.app/Contents/MacOS")
    install(FILES "${CMAKE_BINARY_DIR}/packaging/Info.plist"
            DESTINATION "HelloTauri.app/Contents")
    install(FILES "${PROJECT_SOURCE_DIR}/packaging/macos/hello.icns"
            DESTINATION "HelloTauri.app/Contents/Resources" RENAME HelloTauri.icns)
  elseif(WIN32)
    install(TARGETS HelloTauri RUNTIME DESTINATION .)
  else()
    install(TARGETS HelloTauri RUNTIME DESTINATION bin)
    install(FILES "${PROJECT_SOURCE_DIR}/packaging/linux/hello.desktop"
            DESTINATION share/applications)
    install(FILES "${PROJECT_SOURCE_DIR}/packaging/linux/hello.svg"
            DESTINATION share/icons/hicolor/scalable/apps)
  endif()
endif()


