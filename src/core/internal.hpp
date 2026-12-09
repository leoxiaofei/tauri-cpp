// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Internal application state shared by the core and the platform runtime.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "tauri/app.hpp"
#include "tauri/assets.hpp"
#include "tauri/command.hpp"
#include "tauri/config.hpp"
#include "tauri/event.hpp"
#include "tauri/ipc.hpp"
#include "tauri/plugin.hpp"
#include "tauri/state.hpp"

namespace tauri::detail {

class AppCore;
struct WebviewCore;

/// Platform window implementation (defined by the runtime module).
class WindowImpl;
/// Platform webview implementation (defined by the runtime module).
class WebViewHost;

/// A JS event listener registration.
struct JsListenerEntry {
  std::string label;
  std::string event;
  EventTarget target;
  std::uint32_t handler = 0;
};

/// Per-window state. Handles keep it alive through `shared_ptr`.
struct WebviewCore : std::enable_shared_from_this<WebviewCore> {
  std::shared_ptr<AppCore> app;
  std::string label;

  std::unique_ptr<WindowImpl> window;
  std::unique_ptr<WebViewHost> webview;

  WindowEventHandler window_event_handler;
  std::unordered_map<EventId, WindowEventHandler> extra_window_handlers;
  EventId next_handler_id = 1;
  std::function<bool(const std::string& url)> navigation_handler;
  std::function<void(Webview, const PageLoadPayload&)> page_load_handler;

  std::string current_url;
  Menu window_menu;
  bool has_window_menu = false;
  bool devtools_enabled = true;
  double zoom_factor = 1.0;
  bool is_visible = true;

  mutable std::mutex mutex;
  std::vector<std::string> pending_scripts;

  std::atomic<bool> alive{true};

  WebviewCore() = default;
  ~WebviewCore();

  WebviewCore(const WebviewCore&) = delete;
  WebviewCore& operator=(const WebviewCore&) = delete;

  [[nodiscard]] Window window_handle();
  [[nodiscard]] Webview webview_handle();
  [[nodiscard]] WebviewWindow webview_window_handle();

  /// Executes JS once the webview exists (queues otherwise).
  void eval(std::string js);
  /// Posts a JSON message to the page.
  void post_json(const std::string& json);

  void handle_window_event(const WindowEvent& event);
  void handle_page_load(const std::string& url, PageLoadPayload::Event event);
  [[nodiscard]] bool handle_navigation(const std::string& url);
};

/// Global application state.
class AppCore : public std::enable_shared_from_this<AppCore> {
 public:
  AppCore();
  ~AppCore();

  AppCore(const AppCore&) = delete;
  AppCore& operator=(const AppCore&) = delete;

  // Configuration and metadata.
  Config config;
  PackageInfo package_info;
  std::string tauri_version = "0.1.0";

  // Registries.
  StateManager state;
  Listeners listeners;
  CommandRegistry commands;
  CapabilitySet capabilities;
  std::string invoke_key;
  AssetResolver assets;
  std::unordered_map<std::string, UriSchemeHandler> uri_scheme_protocols;
  std::vector<std::string> initialization_scripts;
  std::vector<WindowEventHook> window_event_hooks;
  std::vector<PageLoadHook> page_load_hooks;
  std::vector<PluginRef> plugins;
  std::function<void(AppHandle&)> setup_hook;

  Menu menu;
  bool menu_visible = true;
  std::vector<TrayIconOptions> tray_options;
  std::vector<std::pair<std::string, std::function<void()>>> global_shortcuts;
  std::function<void(AppHandle&, const std::string&)> menu_event_hook;
  std::function<void(AppHandle&, const TrayIconEvent&)> tray_event_hook;

  // Windows.
  mutable std::mutex mutex;
  std::unordered_map<std::string, std::shared_ptr<WebviewCore>> webviews;
  std::vector<JsListenerEntry> js_listeners;

  // Lifecycle.
  std::atomic<bool> exit_requested{false};
  std::atomic<int> exit_code{0};
  std::atomic<bool> running{false};
  std::atomic<bool> ready{false};

  [[nodiscard]] AppHandle handle();
  [[nodiscard]] std::shared_ptr<WebviewCore> get_webview(std::string_view label) const;

  void register_webview(std::shared_ptr<WebviewCore> webview);
  void unregister_webview(std::string_view label);

  /// Emits an event to native and JS listeners.
  void emit_event(const EmitArgs& args, const EventTarget& target);

  /// Handles one IPC message received from a webview.
  void handle_ipc_message(const std::shared_ptr<WebviewCore>& webview, std::string_view json);

  /// Registers the commands every app exposes (event, window, webview, app,
  /// path).
  void register_builtin_commands();

  /// Installs the default invoke script (JS side of the IPC).
  void install_default_scripts();

  /// Creates the windows declared in `tauri.conf.json`.
  Result<void> create_configured_windows();

  /// Runs the application setup hook and plugins.
  void run_setup();

  void request_exit(int code);

  /// Installs the menu bar, tray icons and global shortcuts after the windows
  /// have been created.
  void install_app_ui();

  /// Routes an activated menu entry (also called by `plugin:menu|click`).
  void handle_menu_click(const std::string& id, const std::string& window_label = {});

  /// Capability path check used by the fs plugin (`true` when unrestricted).
  bool check_fs_path(const std::string& window_label, const std::string& command,
                     const std::filesystem::path& path) const;
  void handle_tray_click(int kind, double x, double y);

  /// Focused-ish window used by the built-in menu actions.
  std::shared_ptr<WebviewCore> active_webview() const;
};

/// JSON message envelope sent from JS:
///   {"cmd": "...", "callbackId": 1, "errorId": 2, "payload": {...}}
struct IpcMessage {
  std::string cmd;
  std::uint32_t callback_id = 0;
  std::uint32_t error_id = 0;
  Json payload;
  HeaderMap headers;
};

/// Builds the JS response envelope for a callback id.
std::string make_response_message(std::uint32_t callback_id, const Response& response);

/// Builds the JS event envelope.
std::string make_event_message(const EmitArgs& args, const std::vector<std::uint32_t>& ids);

/// The JS initialization script installed into every webview.
std::string default_initialization_script(const std::string& invoke_key);

/// Whether `url` is an origin this app trusts for IPC and navigation: the
/// asset origin, configured dev URL, configured window URLs, or a registered
/// custom scheme origin.
bool is_same_origin(std::string_view url, std::string_view origin);
bool is_trusted_ipc_origin(std::string_view url, const Config& config,
                           const std::unordered_map<std::string, UriSchemeHandler>& schemes = {});

/// Inserts the configured CSP as a `<meta>` tag into an HTML asset response.
std::string apply_asset_csp(std::string body, const Config& config);

/// The `http(s)://tauri.localhost/` origin used for app assets.
std::string asset_origin(const Config& config);

}  // namespace tauri::detail
