// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Application, builder and app handle, mirroring `tauri::{App, Builder,
// AppHandle, Context, RunEvent}`.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tauri/assets.hpp"
#include "tauri/command.hpp"
#include "tauri/config.hpp"
#include "tauri/error.hpp"
#include "tauri/event.hpp"
#include "tauri/menu.hpp"
#include "tauri/path.hpp"
#include "tauri/plugin.hpp"
#include "tauri/state.hpp"
#include "tauri/tray.hpp"
#include "tauri/webview_window.hpp"

namespace tauri {

class WebviewWindow;
class AppHandle;

namespace detail {
class AppCore;
/// Returns the managed state registry of an application (internal).
StateManager& state_manager_of(const AppHandle& app);
}  // namespace detail

/// Event delivered to `Builder::on_window_event`.
using WindowEventHook = std::function<void(Window&, const WindowEvent&)>;
/// Event delivered to `Builder::on_page_load`.
using PageLoadHook = std::function<void(Webview&, const PageLoadPayload&)>;

/// A request handled by a custom URI scheme.
struct UriSchemeRequest {
  std::string method;
  std::string uri;
  std::string path;
  HeaderMap headers;
};

/// A response returned from a custom URI scheme handler.
struct UriSchemeResponse {
  unsigned status = 200;
  std::string mime = "application/octet-stream";
  std::string body;
  HeaderMap headers;
};

using UriSchemeHandler = std::function<UriSchemeResponse(const UriSchemeRequest&)>;

/// Events emitted by the application event loop (`RunEvent`).
enum class RunEventKind {
  Ready,
  WindowEvent,
  WebviewEvent,
  MainEventsCleared,
  ExitRequested,
  Exit,
  Reopen,
  Resumed,
};

struct RunEvent {
  RunEventKind kind = RunEventKind::Ready;
  std::string label;
};

/// Allows an exit request to be cancelled (`tauri::ExitRequestApi`).
class ExitRequestApi {
 public:
  void prevent_exit() noexcept { prevented_ = true; }
  [[nodiscard]] bool is_prevented() const noexcept { return prevented_; }

 private:
  bool prevented_ = false;
};

/// Static application context: configuration, package info and assets.
class Context {
 public:
  Context() = default;

  static Context from_config(Config config);
  static Result<Context> from_config_file(const std::filesystem::path& path);
  static Result<Context> from_json(std::string_view json);

  Context& set_asset_resolver(AssetResolver resolver);
  /// Serves the application from a directory (development mode).
  Result<Context> set_assets_directory(const std::filesystem::path& directory);

  [[nodiscard]] const Config& config() const noexcept { return config_; }
  [[nodiscard]] Config& config() noexcept { return config_; }
  [[nodiscard]] const PackageInfo& package_info() const noexcept { return package_info_; }
  [[nodiscard]] const AssetResolver& assets() const noexcept { return assets_; }
  [[nodiscard]] const std::string& identifier() const noexcept { return config_.identifier; }

 private:
  Config config_;
  PackageInfo package_info_;
  AssetResolver assets_;
};

/// Application handle. Cheap to copy; keeps the application alive.
class AppHandle {
 public:
  AppHandle() = default;
  explicit AppHandle(std::shared_ptr<detail::AppCore> core) : core_(std::move(core)) {}

  [[nodiscard]] bool is_valid() const noexcept { return static_cast<bool>(core_); }

  /// Looks up a window by label.
  [[nodiscard]] WebviewWindow get_webview_window(std::string_view label) const;
  [[nodiscard]] std::vector<WebviewWindow> webview_windows() const;

  /// Emits an event to JS and C++ listeners.
  template <typename T>
  void emit(std::string_view event, const T& payload) const {
    emit_json(event, to_json_string(payload));
  }
  void emit_json(std::string_view event, std::string payload_json) const;

  template <typename T>
  void emit_to(const EventTarget& target, std::string_view event, const T& payload) const {
    emit_to_json(target, event, to_json_string(payload));
  }
  void emit_to_json(const EventTarget& target, std::string_view event,
                    std::string payload_json) const;

  [[nodiscard]] EventId listen(std::string_view event, EventHandler handler) const;
  [[nodiscard]] EventId once(std::string_view event, EventHandler handler) const;
  void unlisten(EventId id) const;

  /// Managed state access.
  template <typename T>
  [[nodiscard]] State<T> state() const {
    return detail::state_manager_of(*this).template get<T>();
  }
  template <typename T>
  bool manage(T value) const {
    return detail::state_manager_of(*this).manage<T>(std::move(value));
  }
  template <typename T>
  bool remove_state() const {
    return detail::state_manager_of(*this).template remove<T>();
  }

  /// Registers a plugin at runtime.
  void plugin(PluginRef plugin) const;

  /// Runs a function on the main (UI) thread.
  void run_on_main_thread(std::function<void()> task) const;

  /// Replaces the application menu bar (`Menu::default_app_menu()` for the
  /// platform default).
  void set_menu(Menu menu) const;
  void remove_menu() const;
  void show_menu() const;
  void hide_menu() const;

  /// Looks up a tray icon by id.
  [[nodiscard]] TrayIcon tray_by_id(std::string_view id) const;

  /// Registers/unregisters a system-wide shortcut at runtime.
  [[nodiscard]] Result<void> register_global_shortcut(std::string accelerator,
                                                      std::function<void()> handler) const;
  [[nodiscard]] bool unregister_global_shortcut(std::string_view accelerator) const;
  void unregister_all_global_shortcuts() const;

  /// Requests application exit.
  void exit(int exit_code = 0) const;
  /// Restarts the application process.
  void restart() const;

  [[nodiscard]] const Config& config() const;
  [[nodiscard]] const PackageInfo& package_info() const;
  [[nodiscard]] path::PathResolver path() const;
  [[nodiscard]] const AssetResolver& assets() const;

  [[nodiscard]] const std::shared_ptr<detail::AppCore>& core() const noexcept { return core_; }

 private:
  std::shared_ptr<detail::AppCore> core_;
};

/// The running application.
class App {
 public:
  App() = default;
  explicit App(std::shared_ptr<detail::AppCore> core) : core_(std::move(core)) {}

  [[nodiscard]] AppHandle handle() const { return AppHandle(core_); }

  /// Runs the event loop until the application exits.
  Result<void> run();

  /// Runs a single iteration of the event loop.
  Result<void> run_iteration();

  /// Requests exit.
  void exit(int exit_code = 0);

  [[nodiscard]] bool is_valid() const noexcept { return static_cast<bool>(core_); }

  /// Exit code requested through `AppHandle::exit`.
  [[nodiscard]] int exit_code() const;

 private:
  std::shared_ptr<detail::AppCore> core_;
};

/// Builds an application, mirroring `tauri::Builder`.
class Builder {
 public:
  Builder();
  ~Builder();
  Builder(const Builder&) = delete;
  Builder& operator=(const Builder&) = delete;
  Builder(Builder&&) noexcept;
  Builder& operator=(Builder&&) noexcept;

  /// Registers IPC commands.
  Builder& invoke_handler(CommandRegistry registry);
  /// Adds JS to the invoke initialization script.
  Builder& append_invoke_initialization_script(std::string script);
  /// Runs once after the application is ready.
  Builder& setup(std::function<void(AppHandle&)> hook);
  /// Observes window events for every window.
  Builder& on_window_event(WindowEventHook hook);
  /// Observes page loads for every webview.
  Builder& on_page_load(PageLoadHook hook);
  /// Registers a plugin.
  Builder& plugin(PluginRef plugin);
  /// Registers managed state.
  template <typename T>
  Builder& manage(T value) {
    add_state_initializer([value = std::move(value)](StateManager& state) mutable {
      state.manage<T>(std::move(value));
    });
    return *this;
  }
  /// Registers a custom URI scheme handler.
  Builder& register_uri_scheme_protocol(std::string scheme, UriSchemeHandler handler);
  /// Sets the application menu bar.
  Builder& menu(Menu menu);
  /// Called when a menu entry is activated (after the built-in actions).
  Builder& on_menu_event(std::function<void(AppHandle&, const std::string&)> handler);
  /// Adds a system tray icon.
  Builder& tray(TrayIconOptions options);
  /// Called for tray icon clicks.
  Builder& on_tray_icon_event(std::function<void(AppHandle&, const TrayIconEvent&)> handler);
  /// Registers a system-wide keyboard shortcut (e.g. `"CmdOrCtrl+Shift+T"`).
  Builder& global_shortcut(std::string accelerator, std::function<void()> handler);
  /// Sets the logging level (`trace`, `debug`, `info`, `warn`, `error`).
  Builder& log_level(std::string level);

  /// Builds the application and creates the configured windows.
  Result<App> build(const Context& context);
  /// Builds and runs the application (blocking).
  Result<void> run(const Context& context);

 private:
  /// Adds a state initializer executed when the app is built (internal).
  void add_state_initializer(std::function<void(StateManager&)> initializer);

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace tauri
