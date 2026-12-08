// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `updater` plugin.
#pragma once

#include "tauri/plugin.hpp"

namespace tauri::plugins {

/// Updater plugin, configured through `plugins.updater` in `tauri.conf.json`:
///
///   "plugins": {
///     "updater": {
///       "endpoints": ["https://example.com/latest.json"],
///       "pubkey": "RWQ..."
///     }
///   }
///
/// Commands (`plugin:updater|<name>`):
///   check               -> null | {available, version, notes, pubDate, url, signature,
///   currentVersion, target} download_and_install -> string (installed version, "" when up to date)
class UpdaterPlugin final : public Plugin {
 public:
  [[nodiscard]] std::string name() const override { return "updater"; }
  [[nodiscard]] CommandRegistry commands() override;
};

}  // namespace tauri::plugins
