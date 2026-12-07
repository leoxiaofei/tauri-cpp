# Embeds a frontend directory into a C++ translation unit.
#
#   tauri_embed_assets(<target> INPUT <dir> OUTPUT <file.cpp> [CONFIG <file>])
#
# The generated unit exposes:
#   const std::unordered_map<std::string, std::string>* tauri_embedded_assets();
#   const std::string* tauri_embedded_config();   (when CONFIG is given)
include_guard(GLOBAL)

add_executable(tauri_asset_embed "${PROJECT_SOURCE_DIR}/tools/asset_embed.cpp")
set_target_properties(tauri_asset_embed PROPERTIES RUNTIME_OUTPUT_DIRECTORY
                                                  "${CMAKE_BINARY_DIR}/tools")

function(tauri_embed_assets target)
  cmake_parse_arguments(ARG "" "INPUT;OUTPUT;CONFIG" "" ${ARGN})
  if(NOT ARG_INPUT OR NOT ARG_OUTPUT)
    message(FATAL_ERROR "tauri_embed_assets requires INPUT and OUTPUT")
  endif()

  set(_tauri_embed_args --input "${ARG_INPUT}" --output "${ARG_OUTPUT}")
  if(ARG_CONFIG)
    list(APPEND _tauri_embed_args --config "${ARG_CONFIG}")
  endif()

  add_custom_command(
    OUTPUT "${ARG_OUTPUT}"
    COMMAND $<TARGET_FILE:tauri_asset_embed> ${_tauri_embed_args}
    DEPENDS tauri_asset_embed "${ARG_INPUT}" ${ARG_CONFIG}
    COMMENT "Embedding ${ARG_INPUT}"
    VERBATIM)

  target_sources(${target} PRIVATE "${ARG_OUTPUT}")
  add_dependencies(${target} tauri_asset_embed)
endfunction()
