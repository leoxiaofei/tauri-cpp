// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `shell` plugin: open URLs and files with the default application.
#pragma once

#include "tauri/plugin.hpp"

namespace tauri::plugins {

/// Shell integration. Commands are exposed as `plugin:shell|<name>`:
///
///   open { path } -> null   (URLs and local paths are both accepted)
class ShellPlugin final : public Plugin {
 public:
  [[nodiscard]] std::string name() const override { return "shell"; }
  [[nodiscard]] CommandRegistry commands() override;
};

}  // namespace tauri::plugins
