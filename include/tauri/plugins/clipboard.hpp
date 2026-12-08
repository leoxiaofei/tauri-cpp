// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `clipboard` plugin: plain-text clipboard access.
#pragma once

#include "tauri/plugin.hpp"

namespace tauri::plugins {

/// Clipboard access. Commands are exposed as `plugin:clipboard|<name>`:
///
///   read_text  -> string ("" when the clipboard has no text)
///   write_text { text } -> null
///   has_text   -> bool
class ClipboardPlugin final : public Plugin {
 public:
  [[nodiscard]] std::string name() const override { return "clipboard"; }
  [[nodiscard]] CommandRegistry commands() override;
};

}  // namespace tauri::plugins
