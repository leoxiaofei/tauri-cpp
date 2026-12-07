// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "scripts.generated.hpp"

#include "tauri/error.hpp"

namespace tauri::detail {

std::string default_initialization_script(const std::string& invoke_key) {
  std::string script;
  script.reserve(kCoreScript.size() + kApiScript.size() + 128);
  script.append(kCoreScript);
  script.push_back('\n');
  script.append(kApiScript);
  script.push_back('\n');
  script += "window.__TAURI_INTERNALS__.invokeKey = ";
  script += '"';
  script += invoke_key;
  script += '"';
  script += ";\n";
  return script;
}

std::string core_script() { return std::string(kCoreScript); }
std::string api_script() { return std::string(kApiScript); }

}  // namespace tauri::detail
