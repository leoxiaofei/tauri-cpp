// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Platform-neutral runtime vocabulary shared by every backend.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "tauri/config.hpp"
#include "tauri/dpi.hpp"
#include "tauri/error.hpp"

namespace tauri::detail {

class WebViewHost;
class WindowImpl;
struct WebviewCore;

/// Options used to create a native window. Text is UTF-8; sizes are logical
/// pixels and converted by the platform backend.
struct WindowOptions {
  std::string title;
  int width = 800;
  int height = 600;
  std::optional<int> x;
  std::optional<int> y;
  int min_width = 0;
  int min_height = 0;
  int max_width = 0;
  int max_height = 0;
  bool resizable = true;
  bool maximizable = true;
  bool minimizable = true;
  bool closable = true;
  bool decorations = true;
  bool transparent = false;
  bool always_on_top = false;
  bool always_on_bottom = false;
  bool visible = true;
  bool center = false;
  bool fullscreen = false;
  bool maximized = false;
  bool focused = true;
  bool skip_taskbar = false;
  bool shadow = true;
  bool devtools = true;
  bool zoom_hotkeys = false;
  Theme theme = Theme::Auto;
  std::string background_color;
};

/// Options used to create the web engine instance.
struct WebViewOptions {
  /// Bundle identifier, used for per-app data directories.
  std::string app_identifier;
  /// Explicit user data directory (optional).
  std::string data_directory;
  std::string additional_browser_args;
  std::string user_agent;
  bool devtools = true;
  bool transparent = false;
  bool zoom_hotkeys = false;
  double zoom_factor = 1.0;
};

/// Absolute path of the running executable.
std::filesystem::path executable_path();

/// Starts a new instance of the application and requests the current one to
/// exit. Used by `AppHandle::restart`.
void restart_process();

/// Origin used by the asset protocol (`https://tauri.localhost` on Windows,
/// `tauri://localhost` on macOS and Linux).
const char* default_asset_origin();

}  // namespace tauri::detail
