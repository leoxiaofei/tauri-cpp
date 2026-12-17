// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Linux (GTK3 + WebKitGTK) backend (internal).
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "runtime_common.hpp"

namespace tauri::detail {

/// GTK main loop and main-thread task queue.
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
  [[nodiscard]] int exit_code() const noexcept { return exit_code_; }
  [[nodiscard]] bool quitting() const noexcept { return quitting_; }

 private:
  EventLoop() = default;

  std::mutex tasks_mutex_;
  std::thread::id main_thread_{};
  bool quitting_ = false;
  int exit_code_ = 0;
  bool initialized_ = false;
};

/// GtkWindow wrapper (the WebKitWebView is attached separately).
class WindowImpl {
 public:
  WindowImpl();
  ~WindowImpl();

  WindowImpl(const WindowImpl&) = delete;
  WindowImpl& operator=(const WindowImpl&) = delete;

  Result<void> create(WebviewCore* owner, const WindowOptions& options);
  void destroy();

  [[nodiscard]] bool is_valid() const noexcept;
  [[nodiscard]] void* native_handle() const noexcept;
  [[nodiscard]] double scale_factor() const noexcept;

  void set_title(const std::string& title);
  [[nodiscard]] std::string title() const;
  void set_size(int width, int height);
  [[nodiscard]] PhysicalSize inner_size() const;
  [[nodiscard]] PhysicalSize outer_size() const;
  void set_position(int x, int y);
  [[nodiscard]] PhysicalPosition inner_position() const;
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
  void set_background_color(const std::string& color);

  void request_close();
  void force_destroy();
  /// Cuts the link to the owning `WebviewCore`, so that destroying the window
  /// no longer dispatches events to it.
  void detach() noexcept { owner_ = nullptr; webview_ = nullptr; }

  void set_webview(WebViewHost* host) noexcept { webview_ = host; }
  void set_webview_bounds();

  /// GtkBox that hosts the menu bar and the web view.
  [[nodiscard]] void* content_container() const noexcept;

  /// Signal entry points.
  void notify_resized();
  void notify_moved();
  void notify_focus(bool focused);
  void notify_closing();
  [[nodiscard]] bool should_close();

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
  WebviewCore* owner_ = nullptr;
  WebViewHost* webview_ = nullptr;
};

/// WebKitWebView hosted by a GtkWindow.
class WebViewHost {
 public:
  explicit WebViewHost(WebviewCore* owner);
  ~WebViewHost();

  WebViewHost(const WebViewHost&) = delete;
  WebViewHost& operator=(const WebViewHost&) = delete;

  Result<void> create(WindowImpl* parent, const WebViewOptions& options);
  void destroy();

  [[nodiscard]] bool is_ready() const noexcept { return ready_; }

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
  bool ready_ = false;
};

}  // namespace tauri::detail
