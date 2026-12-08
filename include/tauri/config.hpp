// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// `tauri.conf.json` configuration model, mirroring `tauri_utils::config`.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "tauri/capabilities.hpp"
#include "tauri/dpi.hpp"
#include "tauri/json.hpp"

namespace tauri {

/// Configuration of a window defined in `tauri.conf.json` (`app.windows[]`).
struct WindowConfig {
  std::string label = "main";
  /// `WebviewUrl`: either an app-relative path or an absolute http(s) URL.
  std::string url = "index.html";
  std::string title;
  double width = 800.0;
  double height = 600.0;
  std::optional<double> x;
  std::optional<double> y;
  std::optional<double> min_width;
  std::optional<double> min_height;
  std::optional<double> max_width;
  std::optional<double> max_height;
  bool resizable = true;
  bool maximizable = true;
  bool minimizable = true;
  bool closable = true;
  bool fullscreen = false;
  bool focus = true;
  bool transparent = false;
  bool maximized = false;
  bool visible = true;
  bool decorations = true;
  bool always_on_top = false;
  bool always_on_bottom = false;
  bool content_protected = false;
  bool skip_taskbar = false;
  bool center = false;
  bool shadow = true;
  bool devtools = true;
  bool zoom_hotkeys_enabled = false;
  bool drag_drop_enabled = true;
  std::string theme;
  std::string title_bar_style;
  bool hidden_title = false;
  std::string background_color;
  std::string additional_browser_args;
  /// Logical size used when `width`/`height` are not absolute.
  bool use_https_scheme = true;
  std::string proxy_url;
};

struct SecurityConfig {
  std::string csp;
  bool freeze_prototype = false;
  bool dangerous_disable_asset_csp_modification = false;
};

struct AppConfig {
  std::vector<WindowConfig> windows;
  SecurityConfig security;
  bool with_global_tauri = false;
  std::string tray_icon;
  /// Capability identifiers referenced by `app.security.capabilities`.
  std::vector<std::string> capability_refs;
  /// Inline capabilities plus the ones loaded from `capabilities/*.json`.
  std::vector<Capability> capability_defs;
  bool enable_gtk_app_id = false;
};

struct BuildConfig {
  std::string frontend_dist;
  std::string dev_url;
  std::string before_dev_command;
  std::string before_build_command;
  std::string before_bundle_command;
  std::vector<std::string> additional_watch_folders;
};

struct BundleConfig {
  bool active = false;
  std::vector<std::string> targets;
  std::vector<std::string> icon;
  std::string publisher;
  std::string category;
  std::string short_description;
  std::string long_description;
  std::string copyright;
  std::string resources;  // modelled as raw JSON in `raw`
};

/// The full application configuration.
struct Config {
  std::string product_name = "tauri-app";
  std::string version = "0.1.0";
  std::string identifier = "com.tauri.app";
  std::string main_binary_name;
  BuildConfig build;
  AppConfig app;
  BundleConfig bundle;
  /// The raw configuration document, for plugins and forward compatibility.
  Json raw;

  /// Parse a configuration document.
  static Result<Config> parse(std::string_view json);
  /// Load a configuration file from disk.
  static Result<Config> from_file(const std::filesystem::path& path);

  /// Look up a window configuration by label.
  [[nodiscard]] const WindowConfig* window_config(std::string_view label) const;

  /// The `plugins` section of the configuration (e.g. `plugins.updater`).
  [[nodiscard]] JsonRef plugins() const { return raw.ref().get("plugins"); }
};

/// Information about the running application package, mirroring
/// `tauri::PackageInfo`.
struct PackageInfo {
  std::string name;
  std::string version;
  std::string authors;
  std::string description;
  std::string crate_name;
};

}  // namespace tauri
