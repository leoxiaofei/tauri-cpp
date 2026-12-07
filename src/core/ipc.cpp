// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "tauri/ipc.hpp"

namespace tauri {

InvokeError InvokeError::from_message(std::string_view message) {
  auto parsed = Json::parse(message);
  if (parsed) {
    return InvokeError(std::move(*parsed));
  }
  JsonWriter writer;
  writer.string(message);
  auto fallback = Json::parse(writer.dump());
  if (!fallback) {
    return InvokeError(Json::parse("\"unknown error\"").value());
  }
  return InvokeError(std::move(*fallback));
}

}  // namespace tauri
