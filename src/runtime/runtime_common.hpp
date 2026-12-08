// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Platform-neutral runtime vocabulary shared by every backend.
#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "tauri/config.hpp"
#include "tauri/dpi.hpp"
#include "tauri/error.hpp"
#include "tauri/menu.hpp"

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

// ---------------------------------------------------------------------------
// Native dialogs, clipboard and shell (used by the built-in plugins)
// ---------------------------------------------------------------------------

struct FileDialogOptions {
  std::string title;
  std::string default_path;
  /// Filter list in the Tauri form: `"Images:png,jpg;Text files:txt,md"`.
  std::string filters;
  bool directory = false;
  bool multiple = false;
};

struct FileDialogResult {
  std::vector<std::string> paths;
};

/// One entry of `FileDialogOptions::filters` (`"Images:png,jpg"`).
struct DialogFilter {
  std::string name;
  std::vector<std::string> extensions;
};

/// Parses the Tauri filter syntax (`"Images:png,jpg;Text:txt,md"`). A missing
/// `:extensions` part means "all files".
inline std::vector<DialogFilter> parse_dialog_filters(std::string_view filters) {
  std::vector<DialogFilter> result;
  std::size_t start = 0;
  while (start <= filters.size()) {
    const std::size_t end = filters.find(';', start);
    const std::string_view part =
        filters.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
    if (!part.empty()) {
      const std::size_t colon = part.find(':');
      DialogFilter filter;
      filter.name = std::string(colon == std::string_view::npos ? part : part.substr(0, colon));
      if (colon != std::string_view::npos) {
        std::string_view extensions = part.substr(colon + 1);
        std::size_t extension_start = 0;
        while (extension_start <= extensions.size()) {
          const std::size_t extension_end = extensions.find(',', extension_start);
          std::string_view extension =
              extensions.substr(extension_start, extension_end == std::string_view::npos
                                                     ? std::string_view::npos
                                                     : extension_end - extension_start);
          if (!extension.empty()) {
            if (extension.front() == '.') extension.remove_prefix(1);
            filter.extensions.emplace_back(extension);
          }
          if (extension_end == std::string_view::npos) break;
          extension_start = extension_end + 1;
        }
      }
      result.push_back(std::move(filter));
    }
    if (end == std::string_view::npos) break;
    start = end + 1;
  }
  return result;
}

/// Shows the native open dialog. Must be called on the main thread.
Result<FileDialogResult> dialog_open(const FileDialogOptions& options);
/// Shows the native save dialog; returns an empty string when cancelled.
Result<std::string> dialog_save(const FileDialogOptions& options);
/// Shows a native message dialog. `kind` is `info`, `warning` or `error`.
Result<void> dialog_message(const std::string& title, const std::string& message,
                            const std::string& kind);

Result<std::string> clipboard_read_text();
Result<void> clipboard_write_text(const std::string& text);
bool clipboard_has_text();

/// Opens a URL or file with the default application.
Result<void> shell_open(const std::string& target);

// ---------------------------------------------------------------------------
// Application menu bar, tray icons and global shortcuts
// ---------------------------------------------------------------------------

using MenuClickCallback = std::function<void(const std::string& id)>;

/// Installs (or replaces) the application menu bar. Must run on the main
/// thread; the callback is invoked whenever an entry is activated.
Result<void> set_app_menu(const Menu& menu, MenuClickCallback callback);
Result<void> remove_app_menu();
Result<void> set_app_menu_visible(bool visible);

/// Installs/removes a window-level menu bar. Backends that only support an
/// application-wide menu (macOS) return `Error::unsupported`.
Result<void> set_window_menu(void* native_window, const Menu& menu, MenuClickCallback callback);
Result<void> remove_window_menu(void* native_window);

struct TrayCreateOptions {
  std::string id;
  std::string tooltip;
  std::string icon;
  Menu menu;
};

using TrayMenuClickCallback = std::function<void(const std::string& id)>;
using TrayClickCallback = std::function<void(int kind, double x, double y)>;

Result<void> create_tray(const TrayCreateOptions& options, TrayMenuClickCallback menu_callback,
                         TrayClickCallback click_callback);
Result<void> remove_tray(const std::string& id);
Result<void> set_tray_menu(const std::string& id, const Menu& menu,
                           TrayMenuClickCallback menu_callback);
Result<void> set_tray_tooltip(const std::string& id, const std::string& tooltip);
Result<void> set_tray_visible(const std::string& id, bool visible);
Result<void> set_tray_icon(const std::string& id, const std::string& icon);
bool tray_is_visible(const std::string& id);

/// HTTP(S) GET via the platform stack (WinHTTP / NSURLSession / libcurl).
/// `file://` URLs are handled by the core wrapper before reaching this.
struct HttpResponse {
  long status = 0;
  std::string body;
  std::map<std::string, std::string> headers;
};

Result<HttpResponse> http_get(const std::string& url, const std::vector<std::string>& headers = {});
Result<std::string> http_get_text(const std::string& url,
                                  const std::vector<std::string>& headers = {});

Result<HttpResponse> platform_http_get(const std::string& url,
                                       const std::vector<std::string>& headers);
Result<void> http_download(const std::string& url, const std::filesystem::path& destination);
Result<void> platform_http_download(const std::string& url,
                                    const std::filesystem::path& destination);

/// Launches a downloaded update package (installer/archive) with the platform
/// shell. The application is expected to exit afterwards.
Result<void> install_update_package(const std::filesystem::path& package);

Result<void> register_global_shortcut(const std::string& accelerator,
                                      std::function<void()> handler);
Result<void> unregister_global_shortcut(const std::string& accelerator);
void unregister_all_global_shortcuts();

}  // namespace tauri::detail
