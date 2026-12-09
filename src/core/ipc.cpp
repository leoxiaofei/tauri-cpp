// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "tauri/ipc.hpp"

namespace tauri {

InvokeError InvokeError::from_message(std::string_view message) {
  // Error messages are plain text. Parsing them as JSON would change their
  // type when a message happens to look like a number/bool/object.
  JsonWriter writer;
  writer.string(message);
  auto value = Json::parse(writer.dump());
  if (!value) {
    return InvokeError(Json::parse("\"unknown error\"").value());
  }
  return InvokeError(std::move(*value));
}

}  // namespace tauri
