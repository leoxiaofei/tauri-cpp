// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `dialog` plugin: native open/save/message dialogs.
#pragma once

#include "tauri/plugin.hpp"

namespace tauri::plugins {

/// Native dialogs. Commands are exposed as `plugin:dialog|<name>`:
///
///   open    { title?, defaultPath?, filters?, directory?, multiple? }
///           -> string[] (empty when cancelled)
///   save    { title?, defaultPath?, filters? } -> string ("" when cancelled)
///   message { title, message, kind? } -> null
class DialogPlugin final : public Plugin {
 public:
  [[nodiscard]] std::string name() const override { return "dialog"; }
  [[nodiscard]] CommandRegistry commands() override;
};

}  // namespace tauri::plugins
