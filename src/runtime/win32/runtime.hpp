// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Win32 + WebView2 runtime (internal).
#pragma once

#include <windows.h>

#include <objbase.h>
#include <unknwn.h>

#include <WebView2.h>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "tauri/config.hpp"
#include "tauri/dpi.hpp"
#include "tauri/error.hpp"

namespace tauri::detail {

struct WebviewCore;
class WebViewHost;

/// Options used to create a native window.
struct WindowOptions {
  std::wstring title;
  int width = 800;
  int height = 600;
  int x = CW_USEDEFAULT;
  int y = CW_USEDEFAULT;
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
  std::wstring background_color;
};

/// Options used to create a WebView2 instance.
struct WebViewOptions {
  std::wstring user_data_directory;
  std::wstring additional_browser_args;
  std::string user_agent;
  bool devtools = true;
  bool transparent = false;
  bool zoom_hotkeys = false;
  double zoom_factor = 1.0;
};

/// Win32 top-level window plus a WebView2 child.
class WindowImpl {
 public:
  WindowImpl();
  ~WindowImpl();

  WindowImpl(const WindowImpl&) = delete;
  WindowImpl& operator=(const WindowImpl&) = delete;

  Result<void> create(WebviewCore* owner, const WindowOptions& options,
                      const WebViewOptions& web_options);
  void destroy();

  [[nodiscard]] HWND hwnd() const noexcept { return hwnd_; }
  [[nodiscard]] bool is_valid() const noexcept { return hwnd_ != nullptr && IsWindow(hwnd_); }
  [[nodiscard]] double scale_factor() const noexcept { return scale_factor_; }
  [[nodiscard]] WebViewHost* webview() const noexcept { return webview_; }

  void set_title(const std::wstring& title);
  [[nodiscard]] std::wstring title() const;
  void set_size(int width, int height);
  [[nodiscard]] PhysicalSize inner_size() const;
  [[nodiscard]] PhysicalSize outer_size() const;
  void set_position(int x, int y);
  [[nodiscard]] PhysicalPosition outer_position() const;
  void set_resizable(bool resizable);
  [[nodiscard]] bool is_resizable() const;
  void set_decorations(bool decorations);
  [[nodiscard]] bool is_decorated() const;
  void set_always_on_top(bool value);
  [[nodiscard]] bool is_always_on_top() const;
  void set_fullscreen(bool fullscreen);
  [[nodiscard]] bool is_fullscreen() const;
  void set_maximized(bool maximized);
  [[nodiscard]] bool is_maximized() const;
  void set_minimized(bool minimized);
  [[nodiscard]] bool is_minimized() const;
  void set_visible(bool visible);
  [[nodiscard]] bool is_visible() const;
  void set_focus();
  void set_skip_taskbar(bool skip);
  void set_theme(Theme theme);
  [[nodiscard]] Theme theme() const;
  void center();
  void start_dragging();
  void set_size_limits(int min_width, int min_height, int max_width, int max_height);

  /// Sends the close request through the owner; destroys when accepted.
  void request_close();
  /// Destroys the native window immediately.
  void force_destroy();

  void set_webview_bounds();
  /// Attaches a (not owned) WebView2 host to the window.
  void set_webview(WebViewHost* host) noexcept { webview_ = host; }

  /// Native window procedure dispatch (called by the class WndProc).
  LRESULT handle_message(UINT message, WPARAM wparam, LPARAM lparam);

 private:
  static LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  void on_dpi_changed(UINT dpi);
  void apply_theme();

  HWND hwnd_ = nullptr;
  WebviewCore* owner_ = nullptr;
  WebViewHost* webview_ = nullptr;
  double scale_factor_ = 1.0;
  UINT dpi_ = 96;
  int width_ = 800;
  int height_ = 600;
  bool resizable_ = true;
  bool decorations_ = true;
  bool always_on_top_ = false;
  bool fullscreen_ = false;
  bool maximized_ = false;
  bool skip_taskbar_ = false;
  bool destroy_requested_ = false;
  Theme theme_ = Theme::Auto;
  RECT restore_rect_{};
  bool min_tracking_set_ = false;
  POINT min_tracking_size_{};
  bool max_tracking_set_ = false;
  POINT max_tracking_size_{};
};

/// Win32 message loop and main-thread task queue.
class EventLoop {
 public:
  static EventLoop& instance();

  Result<void> init();
  /// Runs the loop until exit; returns the exit code.
  int run();
  /// Runs one iteration; returns false when the loop should stop.
  bool run_iteration();

  void exit(int code);
  void post(std::function<void()> task);
  [[nodiscard]] bool is_main_thread() const;
  [[nodiscard]] DWORD thread_id() const noexcept { return thread_id_; }
  [[nodiscard]] HINSTANCE hinstance() const noexcept { return instance_; }
  [[nodiscard]] int exit_code() const noexcept { return exit_code_; }
  [[nodiscard]] bool quitting() const noexcept { return quitting_; }

 private:
  EventLoop() = default;
  static LRESULT CALLBACK TaskWndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  void drain_tasks();

  HINSTANCE instance_ = nullptr;
  HWND task_hwnd_ = nullptr;
  DWORD thread_id_ = 0;
  std::mutex tasks_mutex_;
  std::vector<std::function<void()>> tasks_;
  bool quitting_ = false;
  int exit_code_ = 0;
  bool initialized_ = false;
};

/// WebView2 controller hosted by a Win32 window.
class WebViewHost {
 public:
  explicit WebViewHost(WebviewCore* owner);
  ~WebViewHost();

  WebViewHost(const WebViewHost&) = delete;
  WebViewHost& operator=(const WebViewHost&) = delete;

  Result<void> create(HWND parent, const WindowOptions& window, const WebViewOptions& options);
  void destroy();

  [[nodiscard]] bool is_ready() const noexcept { return ready_; }
  [[nodiscard]] HWND hwnd() const noexcept { return parent_; }

  void set_bounds(int x, int y, int width, int height);
  void set_visible(bool visible);
  void navigate(const std::string& url);
  void navigate_to_string(const std::string& html);
  void eval(const std::string& js);
  void post_json(const std::string& json);
  void reload();
  [[nodiscard]] std::string url() const;
  void open_devtools();
  void close_devtools();
  void set_zoom(double factor);
  [[nodiscard]] double zoom() const;
  void print();
  void clear_browsing_data();
  void add_initialization_script(const std::string& script);
  void flush_pending_scripts();

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
  WebviewCore* owner_ = nullptr;
  HWND parent_ = nullptr;
  bool ready_ = false;
};

/// All monitors attached to the system.
std::vector<Monitor> available_monitors();

/// Monitor containing the given physical point.
std::optional<Monitor> monitor_from_point(double x, double y);

/// Current physical cursor position.
PhysicalPosition cursor_position();

}  // namespace tauri::detail
