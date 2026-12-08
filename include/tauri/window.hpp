// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Window handle and builder, mirroring `tauri::Window` / `WindowBuilder`.
#pragma once

#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "tauri/dpi.hpp"
#include "tauri/error.hpp"
#include "tauri/event.hpp"
#include "tauri/menu.hpp"

namespace tauri {

class AppHandle;
class WebviewWindow;
namespace detail {
class AppCore;
struct WebviewCore;
}  // namespace detail

/// Physical cursor icons (`tauri::CursorIcon`).
enum class CursorIcon {
  Default,
  Crosshair,
  Hand,
  Arrow,
  Move,
  Text,
  Wait,
  Help,
  Progress,
  NotAllowed,
  ContextMenu,
  Cell,
  VerticalText,
  Alias,
  Copy,
  NoDrop,
  Grab,
  Grabbing,
  AllScroll,
  ZoomIn,
  ZoomOut,
  EResize,
  NResize,
  NeResize,
  NwResize,
  SResize,
  SeResize,
  SwResize,
  WResize,
  EwResize,
  NsResize,
  NeswResize,
  NwseResize,
  ColResize,
  RowResize,
};

enum class WindowEventKind {
  Resized,
  Moved,
  CloseRequested,
  Destroyed,
  Focused,
  ScaleFactorChanged,
  ThemeChanged,
  DragDrop,
};

/// Allows a close request to be cancelled, mirroring `tauri::CloseRequestApi`.
class CloseRequestApi {
 public:
  CloseRequestApi() = default;
  void prevent_close() noexcept { prevented_ = true; }
  [[nodiscard]] bool is_prevented() const noexcept { return prevented_; }

 private:
  bool prevented_ = false;
};

/// An event emitted by a window.
struct WindowEvent {
  WindowEventKind kind = WindowEventKind::Resized;
  PhysicalSize size{};
  PhysicalPosition position{};
  bool focused = false;
  double scale_factor = 1.0;
  Theme theme = Theme::Auto;
  CloseRequestApi* close_api = nullptr;
};

using WindowEventHandler = std::function<void(const WindowEvent&)>;

/// Builder for a window, mirroring `tauri::WindowBuilder`.
class WindowBuilder {
 public:
  explicit WindowBuilder(std::string label, std::shared_ptr<detail::AppCore> core);

  WindowBuilder& title(std::string title) {
    title_ = std::move(title);
    return *this;
  }
  WindowBuilder& inner_size(double width, double height) {
    width_ = width;
    height_ = height;
    return *this;
  }
  WindowBuilder& min_inner_size(double width, double height) {
    min_width_ = width;
    min_height_ = height;
    return *this;
  }
  WindowBuilder& max_inner_size(double width, double height) {
    max_width_ = width;
    max_height_ = height;
    return *this;
  }
  WindowBuilder& position(double x, double y) {
    x_ = x;
    y_ = y;
    return *this;
  }
  WindowBuilder& resizable(bool resizable) {
    resizable_ = resizable;
    return *this;
  }
  WindowBuilder& maximizable(bool value) {
    maximizable_ = value;
    return *this;
  }
  WindowBuilder& minimizable(bool value) {
    minimizable_ = value;
    return *this;
  }
  WindowBuilder& closable(bool value) {
    closable_ = value;
    return *this;
  }
  WindowBuilder& decorations(bool decorations) {
    decorations_ = decorations;
    return *this;
  }
  WindowBuilder& transparent(bool transparent) {
    transparent_ = transparent;
    return *this;
  }
  WindowBuilder& always_on_top(bool always_on_top) {
    always_on_top_ = always_on_top;
    return *this;
  }
  WindowBuilder& visible(bool visible) {
    visible_ = visible;
    return *this;
  }
  WindowBuilder& center() {
    center_ = true;
    return *this;
  }
  WindowBuilder& fullscreen(bool fullscreen) {
    fullscreen_ = fullscreen;
    return *this;
  }
  WindowBuilder& maximized(bool maximized) {
    maximized_ = maximized;
    return *this;
  }
  WindowBuilder& focused(bool focused) {
    focused_ = focused;
    return *this;
  }
  WindowBuilder& theme(Theme theme) {
    theme_ = theme;
    return *this;
  }
  WindowBuilder& skip_taskbar(bool skip) {
    skip_taskbar_ = skip;
    return *this;
  }
  WindowBuilder& shadow(bool shadow) {
    shadow_ = shadow;
    return *this;
  }
  WindowBuilder& on_window_event(WindowEventHandler handler) {
    window_event_handler_ = std::move(handler);
    return *this;
  }

  /// Creates the window. Must be called on the main thread.
  Result<std::shared_ptr<detail::WebviewCore>> build_impl();

 protected:
  std::string label_;
  std::shared_ptr<detail::AppCore> core_;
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
  bool maximizable_ = true;
  bool minimizable_ = true;
  bool closable_ = true;
  bool decorations_ = true;
  bool transparent_ = false;
  bool always_on_top_ = false;
  bool visible_ = true;
  bool center_ = false;
  bool fullscreen_ = false;
  bool maximized_ = false;
  bool focused_ = true;
  bool skip_taskbar_ = false;
  bool shadow_ = true;
  Theme theme_ = Theme::Auto;
  WindowEventHandler window_event_handler_;
};

/// A native window handle, mirroring `tauri::Window`.
class Window {
 public:
  Window() = default;

  [[nodiscard]] bool is_valid() const noexcept;
  [[nodiscard]] std::string label() const;
  [[nodiscard]] AppHandle app_handle() const;

  void set_title(std::string_view title) const;
  [[nodiscard]] std::string title() const;

  void set_size(Size size) const;
  [[nodiscard]] PhysicalSize inner_size() const;
  [[nodiscard]] PhysicalSize outer_size() const;
  void set_position(Position position) const;
  [[nodiscard]] PhysicalPosition inner_position() const;
  [[nodiscard]] PhysicalPosition outer_position() const;

  void set_resizable(bool resizable) const;
  [[nodiscard]] bool is_resizable() const;
  void set_decorations(bool decorations) const;
  [[nodiscard]] bool is_decorated() const;
  void set_always_on_top(bool always_on_top) const;
  [[nodiscard]] bool is_always_on_top() const;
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
  void set_skip_taskbar(bool skip) const;
  void set_theme(Theme theme) const;
  [[nodiscard]] Theme theme() const;
  void center() const;
  void start_dragging() const;
  [[nodiscard]] double scale_factor() const;

  /// Requests the window to close, running close handlers first.
  void close() const;
  /// Destroys the window immediately.
  void destroy() const;

  /// Installs a window-level menu bar (Windows/Linux). On macOS menus are
  /// application-wide; this returns `Error::unsupported`.
  Result<void> set_menu(Menu menu) const;
  Result<void> remove_menu() const;
  [[nodiscard]] bool has_menu() const;

  /// Registers an additional window event handler.
  [[nodiscard]] EventId on_window_event(WindowEventHandler handler) const;
  void remove_window_event_listener(EventId id) const;

  /// Emits an event to all listeners with the window label as target.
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

  /// Platform handle (HWND on Windows).
  [[nodiscard]] void* native_handle() const;

  explicit Window(std::shared_ptr<detail::WebviewCore> impl) : impl_(std::move(impl)) {}
  [[nodiscard]] const std::shared_ptr<detail::WebviewCore>& impl() const noexcept { return impl_; }

 protected:
  std::shared_ptr<detail::WebviewCore> impl_;
};

}  // namespace tauri
