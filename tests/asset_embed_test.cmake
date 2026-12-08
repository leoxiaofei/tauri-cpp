# Regression test for tools/asset_embed.cpp: the generated table must use the
# original relative paths ("index.html") because AssetResolver looks up exact
# paths. Escaped keys ("index_html") make every embedded app serve Not Found.
if(NOT DEFINED EMBED_EXE)
  message(FATAL_ERROR "EMBED_EXE is required")
endif()

set(_dir "${CMAKE_CURRENT_BINARY_DIR}/asset_embed_regression")
file(REMOVE_RECURSE "${_dir}")
file(MAKE_DIRECTORY "${_dir}/input/assets")
file(WRITE "${_dir}/input/index.html" "<!doctype html><h1>ok</h1>")
file(WRITE "${_dir}/input/assets/app.js" "console.log(1)")

execute_process(
  COMMAND "${EMBED_EXE}" --input "${_dir}/input" --output "${_dir}/generated.cpp"
  RESULT_VARIABLE _result
  OUTPUT_VARIABLE _output
  ERROR_VARIABLE _error)
if(NOT _result EQUAL 0)
  message(FATAL_ERROR "tauri_asset_embed failed: ${_error}")
endif()

file(READ "${_dir}/generated.cpp" _generated)
if(NOT _generated MATCHES "\"index.html\"")
  message(FATAL_ERROR "generated table lost the original `index.html` key")
endif()
if(NOT _generated MATCHES "\"assets/app.js\"")
  message(FATAL_ERROR "generated table lost the original `assets/app.js` key")
endif()
if(_generated MATCHES "\"index_html\"")
  message(FATAL_ERROR "generated table contains an escaped key (`index_html`)")
endif()

message(STATUS "asset_embed regression test passed")
