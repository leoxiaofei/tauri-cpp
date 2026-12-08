// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `fs` plugin: file system commands exposed to JavaScript.
#pragma once

#include "tauri/plugin.hpp"

namespace tauri::plugins {

/// File system plugin. Commands are exposed as `plugin:fs|<name>`.
///
/// Paths may be absolute or relative to the current working directory. An
/// optional `baseDir` argument resolves them against a Tauri base directory
/// (`AppConfig`, `AppData`, `AppLocalData`, `AppCache`, `AppLog`, `Resource`,
/// `Temp`, `Home`, `Desktop`, `Document`, ...).
class FsPlugin final : public Plugin {
 public:
  [[nodiscard]] std::string name() const override { return "fs"; }
  [[nodiscard]] CommandRegistry commands() override;
};

}  // namespace tauri::plugins
