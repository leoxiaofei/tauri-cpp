// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Combined webview window, mirroring `tauri::WebviewWindow` and its builder.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tauri/config.hpp"
#include "tauri/error.hpp"
#include "tauri/webview.hpp"
#include "tauri/window.hpp"

namespace tauri {

class AppHandle;

/// Builder for a window with an embedded webview, mirroring
/// `tauri::WebviewWindowBuilder`.
class WebviewWindowBuilder {
 public:
  static WebviewWindowBuilder create(std::shared_ptr<detail::AppCore> core, std::string label,
                                     WebviewUrl url);

  /// Constructs a builder from a window configuration (`tauri.conf.json`).
  static WebviewWindowBuilder from_config(std::shared_ptr<detail::AppCore> core,
                                          const WindowConfig& config);

  WebviewWindowBuilder& title(std::string title);
  WebviewWindowBuilder& inner_size(double width, double height);
  WebviewWindowBuilder& min_inner_size(double width, double height);
  WebviewWindowBuilder& max_inner_size(double width, double height);
  WebviewWindowBuilder& position(double x, double y);
  WebviewWindowBuilder& resizable(bool resizable);
  WebviewWindowBuilder& decorations(bool decorations);
  WebviewWindowBuilder& transparent(bool transparent);
  WebviewWindowBuilder& always_on_top(bool always_on_top);
  WebviewWindowBuilder& visible(bool visible);
  WebviewWindowBuilder& center();
  WebviewWindowBuilder& fullscreen(bool fullscreen);
  WebviewWindowBuilder& maximized(bool maximized);
  WebviewWindowBuilder& focused(bool focused);
  WebviewWindowBuilder& skip_taskbar(bool skip);
  WebviewWindowBuilder& theme(Theme theme);
  WebviewWindowBuilder& devtools(bool enabled);
  WebviewWindowBuilder& initialization_script(std::string script);
  WebviewWindowBuilder& user_agent(std::string user_agent);
  WebviewWindowBuilder& additional_browser_args(std::string args);
  WebviewWindowBuilder& background_color(std::string color);
  WebviewWindowBuilder& zoom_hotkeys_enabled(bool enabled);
  WebviewWindowBuilder& on_page_load(std::function<void(Webview, const PageLoadPayload&)> handler);
  WebviewWindowBuilder& on_navigation(std::function<bool(const std::string& url)> handler);
  WebviewWindowBuilder& on_window_event(WindowEventHandler handler);

  /// Creates the window and its webview. Main thread only.
  Result<class WebviewWindow> build();

 private:
  WebviewWindowBuilder(std::shared_ptr<detail::AppCore> core, std::string label, WebviewUrl url);

  std::shared_ptr<detail::AppCore> core_;
  std::string label_;
  WebviewUrl url_;
  std::string title_;
  double width_ = 800.0;
  double height_ = 600.0;
  std::optional<double> x_;
  std::optional<double> y_;
  std::optional<double> min_width_;
  std::optional<double> min_height_;
  std::optional<double> max_width_;
  std::optional<double> max_height_;
  bool resizable_ = true;
  bool decorations_ = true;
  bool transparent_ = false;
  bool always_on_top_ = false;
  bool visible_ = true;
  bool center_ = false;
  bool fullscreen_ = false;
  bool maximized_ = false;
  bool focused_ = true;
  bool skip_taskbar_ = false;
  bool devtools_ = true;
  bool zoom_hotkeys_ = false;
  Theme theme_ = Theme::Auto;
  std::string background_color_;
  std::string user_agent_;
  std::string additional_browser_args_;
  std::vector<std::string> initialization_scripts_;
  std::function<void(Webview, const PageLoadPayload&)> page_load_handler_;
  std::function<bool(const std::string&)> navigation_handler_;
  WindowEventHandler window_event_handler_;
};

/// A window with an embedded webview, mirroring `tauri::WebviewWindow`.
class WebviewWindow {
 public:
  WebviewWindow() = default;

  /// Convenience constructor: builds a window with default settings.
  static Result<WebviewWindow> create(std::shared_ptr<detail::AppCore> core, std::string label,
                                      WebviewUrl url);
  static WebviewWindowBuilder builder(std::shared_ptr<detail::AppCore> core, std::string label,
                                      WebviewUrl url);

  [[nodiscard]] bool is_valid() const noexcept;
  [[nodiscard]] std::string label() const;

  /// The underlying window handle.
  [[nodiscard]] Window window() const;
  /// The underlying webview handle.
  [[nodiscard]] Webview webview() const;
  [[nodiscard]] AppHandle app_handle() const;

  void eval(std::string_view js) const;
  void navigate(std::string_view url) const;
  [[nodiscard]] std::string url() const;
  void open_devtools() const;
  void set_zoom(double scale) const;

  void set_title(std::string_view title) const;
  [[nodiscard]] std::string title() const;
  void set_size(Size size) const;
  [[nodiscard]] PhysicalSize inner_size() const;
  void set_position(Position position) const;
  [[nodiscard]] PhysicalPosition outer_position() const;
  void set_resizable(bool resizable) const;
  [[nodiscard]] bool is_resizable() const;
  void set_decorations(bool decorations) const;
  void set_always_on_top(bool always_on_top) const;
  void set_fullscreen(bool fullscreen) const;
  [[nodiscard]] bool is_fullscreen() const;
  void set_maximized(bool maximized) const;
  [[nodiscard]] bool is_maximized() const;
  void set_minimized(bool minimized) const;
  [[nodiscard]] bool is_minimized() const;
  void set_visible(bool visible) const;
  void show() const;
  void hide() const;
  [[nodiscard]] bool is_visible() const;
  void set_focus() const;
  void center() const;
  void set_theme(Theme theme) const;
  void start_dragging() const;
  [[nodiscard]] double scale_factor() const;
  Result<void> set_menu(Menu menu) const { return window().set_menu(std::move(menu)); }
  Result<void> remove_menu() const { return window().remove_menu(); }
  [[nodiscard]] bool has_menu() const { return window().has_menu(); }
  void close() const;
  void destroy() const;
  [[nodiscard]] void* native_handle() const;

  template <typename T>
  void emit(std::string_view event, const T& payload) const {
    window().emit(event, payload);
  }
  void emit_json(std::string_view event, std::string payload_json) const {
    window().emit_json(event, payload_json);
  }
  template <typename T>
  void emit_to(const EventTarget& target, std::string_view event, const T& payload) const {
    window().emit_to(target, event, payload);
  }
  [[nodiscard]] EventId listen(std::string_view event, EventHandler handler) const {
    return window().listen(event, handler);
  }
  [[nodiscard]] EventId once(std::string_view event, EventHandler handler) const {
    return window().once(event, handler);
  }
  void unlisten(EventId id) const { window().unlisten(id); }

  explicit WebviewWindow(std::shared_ptr<detail::WebviewCore> impl) : impl_(std::move(impl)) {}
  [[nodiscard]] const std::shared_ptr<detail::WebviewCore>& impl() const noexcept { return impl_; }

 private:
  std::shared_ptr<detail::WebviewCore> impl_;
};

}  // namespace tauri
