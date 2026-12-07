// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Plugin API, mirroring `tauri::plugin::Plugin`.
#pragma once

#include <memory>
#include <string>

#include "tauri/command.hpp"
#include "tauri/ipc.hpp"

namespace tauri {

class AppHandle;

/// Base class for application plugins.
///
/// Commands returned by `commands()` are registered under
/// `plugin:<name>|<command>` unless the name already contains a `|`.
class Plugin {
 public:
  virtual ~Plugin() = default;

  [[nodiscard]] virtual std::string name() const = 0;

  /// Called during `Builder::build`, before `setup`.
  virtual void initialize(AppHandle& app) { (void)app; }

  /// Commands exposed to JavaScript.
  [[nodiscard]] virtual CommandRegistry commands() { return CommandRegistry{}; }

  /// Script injected into every webview before page load.
  [[nodiscard]] virtual std::string initialization_script() const { return {}; }
};

using PluginRef = std::shared_ptr<Plugin>;

}  // namespace tauri
