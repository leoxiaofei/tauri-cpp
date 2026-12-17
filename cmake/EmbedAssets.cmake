# Embeds a frontend directory into a C++ translation unit.
#
#   tauri_embed_assets(<target> INPUT <dir> OUTPUT <file.cpp> [CONFIG <file>])
#
# The generated unit exposes:
#   const std::unordered_map<std::string, std::string>* tauri_embedded_assets();
#   const std::string* tauri_embedded_config();   (when CONFIG is given)
#
# Works both from the tauri-cpp tree and from a host project that adds it with
# add_subdirectory(): the tool is found next to this file, and the generated
# unit is rebuilt whenever a file under INPUT changes.
include_guard(GLOBAL)

add_executable(tauri_asset_embed "${CMAKE_CURRENT_LIST_DIR}/../tools/asset_embed.cpp")
set_target_properties(tauri_asset_embed PROPERTIES RUNTIME_OUTPUT_DIRECTORY
                                                  "${CMAKE_BINARY_DIR}/tools")

function(tauri_embed_assets target)
  cmake_parse_arguments(ARG "" "INPUT;OUTPUT;CONFIG" "" ${ARGN})
  if(NOT ARG_INPUT OR NOT ARG_OUTPUT)
    message(FATAL_ERROR "tauri_embed_assets requires INPUT and OUTPUT")
  endif()
  if(NOT IS_DIRECTORY "${ARG_INPUT}")
    message(FATAL_ERROR "tauri_embed_assets: INPUT is not a directory: ${ARG_INPUT}")
  endif()

  set(_tauri_embed_args --input "${ARG_INPUT}" --output "${ARG_OUTPUT}")
  if(ARG_CONFIG)
    list(APPEND _tauri_embed_args --config "${ARG_CONFIG}")
  endif()

  # A directory's own timestamp only changes when entries are added or removed,
  # so the files are listed to catch edits as well.
  file(GLOB_RECURSE _tauri_embed_inputs CONFIGURE_DEPENDS "${ARG_INPUT}/*")

  add_custom_command(
    OUTPUT "${ARG_OUTPUT}"
    COMMAND $<TARGET_FILE:tauri_asset_embed> ${_tauri_embed_args}
    DEPENDS tauri_asset_embed ${_tauri_embed_inputs} ${ARG_CONFIG}
    COMMENT "Embedding ${ARG_INPUT}"
    VERBATIM)

  target_sources(${target} PRIVATE "${ARG_OUTPUT}")
  add_dependencies(${target} tauri_asset_embed)
endfunction()
