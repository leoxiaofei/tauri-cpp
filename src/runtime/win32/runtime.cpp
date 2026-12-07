// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Win32 event loop, window and WebView2 host.

#include "runtime.hpp"

#include <dwmapi.h>
#include <shlwapi.h>
#include <spdlog/spdlog.h>
#include <windowsx.h>
#include <wrl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "../../core/internal.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace tauri::detail {
namespace {

constexpr wchar_t kWindowClassName[] = L"TauriCppWindow";
constexpr wchar_t kTaskClassName[] = L"TauriCppTaskWindow";
constexpr UINT kTaskMessage = WM_APP + 0x41;

std::wstring utf8_to_wide(std::string_view text) {
  if (text.empty()) return {};
  const int size =
      MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring out(static_cast<std::size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
  return out;
}

std::string wide_to_utf8(std::wstring_view text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                       nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size,
                      nullptr, nullptr);
  return out;
}

/// Pumps the thread message queue until `predicate` is true or the timeout
/// elapses. WebView2 creation is asynchronous; the app is single threaded so we
/// must keep the message queue alive while waiting.
bool pump_until(const std::function<bool()>& predicate, DWORD timeout_ms = 20000) {
  const DWORD start = GetTickCount();
  while (!predicate()) {
    if (GetTickCount() - start > timeout_ms) return false;
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      if (msg.message == WM_QUIT) {
        PostQuitMessage(static_cast<int>(msg.wParam));
        return predicate();
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    Sleep(1);
  }
  return true;
}

DWORD dpi_for_window(HWND hwnd) {
  const auto get_dpi = reinterpret_cast<UINT(WINAPI*)(HWND)>(
      GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
  if (get_dpi != nullptr && hwnd != nullptr) return get_dpi(hwnd);
  return 96;
}

void ensure_process_dpi_awareness() {
  static std::once_flag once;
  std::call_once(once, [] {
    const auto set_context = reinterpret_cast<BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT)>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
    if (set_context != nullptr) {
      set_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    } else {
      SetProcessDPIAware();
    }
  });
}

BOOL CALLBACK monitor_enum_proc(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
  auto* out = reinterpret_cast<std::vector<Monitor>*>(data);
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(monitor, &info)) {
    Monitor entry;
    entry.name = wide_to_utf8(info.szDevice);
    entry.position = PhysicalPosition{info.rcMonitor.left, info.rcMonitor.top};
    entry.size =
        PhysicalSize{static_cast<std::uint32_t>(info.rcMonitor.right - info.rcMonitor.left),
                     static_cast<std::uint32_t>(info.rcMonitor.bottom - info.rcMonitor.top)};
    out->push_back(entry);
  }
  return TRUE;
}

}  // namespace

std::vector<Monitor> available_monitors() {
  std::vector<Monitor> monitors;
  EnumDisplayMonitors(nullptr, nullptr, monitor_enum_proc, reinterpret_cast<LPARAM>(&monitors));
  for (auto& monitor : monitors) {
    POINT point{monitor.position.x, monitor.position.y};
    HMONITOR handle = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    UINT dpi = 96;
    const auto get_dpi = reinterpret_cast<HRESULT(WINAPI*)(HMONITOR, int, UINT*)>(
        GetProcAddress(GetModuleHandleW(L"shcore.dll"), "GetDpiForMonitor"));
    if (get_dpi != nullptr) {
      get_dpi(handle, 0, &dpi);
    }
    monitor.scale_factor.factor = static_cast<double>(dpi) / 96.0;
  }
  return monitors;
}

std::optional<Monitor> monitor_from_point(double x, double y) {
  std::optional<Monitor> result;
  const POINT point{static_cast<LONG>(x), static_cast<LONG>(y)};
  const HMONITOR target = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
  std::vector<Monitor> monitors;
  EnumDisplayMonitors(nullptr, nullptr, monitor_enum_proc, reinterpret_cast<LPARAM>(&monitors));
  for (auto& monitor : monitors) {
    RECT rect{monitor.position.x, monitor.position.y,
              monitor.position.x + static_cast<LONG>(monitor.size.width),
              monitor.position.y + static_cast<LONG>(monitor.size.height)};
    if (target != nullptr) {
      MONITORINFO info{};
      info.cbSize = sizeof(info);
      if (GetMonitorInfoW(target, &info)) {
        rect = info.rcMonitor;
      }
    }
    if (point.x >= rect.left && point.x < rect.right && point.y >= rect.top &&
        point.y < rect.bottom) {
      result = monitor;
      break;
    }
  }
  return result;
}

PhysicalPosition cursor_position() {
  POINT point{};
  GetCursorPos(&point);
  return PhysicalPosition{point.x, point.y};
}

// ---------------------------------------------------------------------------
// EventLoop
// ---------------------------------------------------------------------------

EventLoop& EventLoop::instance() {
  static EventLoop loop;
  return loop;
}

Result<void> EventLoop::init() {
  if (initialized_) return {};
  ensure_process_dpi_awareness();

  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
    return unexpected(Error::runtime("failed to initialize COM"));
  }

  instance_ = GetModuleHandleW(nullptr);
  thread_id_ = GetCurrentThreadId();

  WNDCLASSEXW task_class{};
  task_class.cbSize = sizeof(task_class);
  task_class.lpfnWndProc = &EventLoop::TaskWndProc;
  task_class.hInstance = instance_;
  task_class.lpszClassName = kTaskClassName;
  RegisterClassExW(&task_class);

  task_hwnd_ = CreateWindowExW(0, kTaskClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                               instance_, nullptr);
  if (task_hwnd_ == nullptr) {
    return unexpected(Error::window("failed to create the message window"));
  }

  initialized_ = true;
  return {};
}

LRESULT CALLBACK EventLoop::TaskWndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == kTaskMessage) {
    EventLoop::instance().drain_tasks();
    return 0;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

void EventLoop::post(std::function<void()> task) {
  if (!task) return;
  // Always defer to the next message loop iteration: WebView2 does not allow
  // re-entrant calls (e.g. ExecuteScript) from inside its own event handlers.
  {
    std::lock_guard<std::mutex> lock(tasks_mutex_);
    tasks_.push_back(std::move(task));
  }
  if (task_hwnd_ != nullptr) {
    PostMessageW(task_hwnd_, kTaskMessage, 0, 0);
  }
}

void EventLoop::drain_tasks() {
  std::vector<std::function<void()>> tasks;
  {
    std::lock_guard<std::mutex> lock(tasks_mutex_);
    tasks.swap(tasks_);
  }
  if (!tasks.empty()) logger()->debug("draining {} main-thread task(s)", tasks.size());
  for (auto& task : tasks) {
    try {
      task();
    } catch (const std::exception& error) {
      logger()->error("main thread task failed: {}", error.what());
    }
  }
}

bool EventLoop::is_main_thread() const { return thread_id_ == GetCurrentThreadId(); }

void EventLoop::exit(int code) {
  exit_code_ = code;
  quitting_ = true;
  if (is_main_thread()) {
    PostQuitMessage(code);
  } else {
    post([code] { PostQuitMessage(code); });
  }
}

bool EventLoop::run_iteration() {
  MSG msg;
  if (quitting_) return false;
  if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
    if (msg.message == WM_QUIT) {
      quitting_ = true;
      exit_code_ = static_cast<int>(msg.wParam);
      return false;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  } else {
    MsgWaitForMultipleObjects(0, nullptr, FALSE, 16, QS_ALLINPUT);
  }
  return !quitting_;
}

int EventLoop::run() {
  MSG msg;
  while (!quitting_) {
    const BOOL result = GetMessageW(&msg, nullptr, 0, 0);
    if (result == 0 || result == -1) break;
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  quitting_ = true;
  return exit_code_;
}

// ---------------------------------------------------------------------------
// WindowImpl
// ---------------------------------------------------------------------------

WindowImpl::WindowImpl() = default;
WindowImpl::~WindowImpl() { destroy(); }

Result<void> WindowImpl::create(WebviewCore* owner, const WindowOptions& options,
                                const WebViewOptions& web_options) {
  owner_ = owner;
  ensure_process_dpi_awareness();

  static std::once_flag class_once;
  std::call_once(class_once, [] {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = &WindowImpl::WndProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = kWindowClassName;
    RegisterClassExW(&window_class);
  });

  dpi_ = 96;
  scale_factor_ = 1.0;
  theme_ = options.theme;

  // Temporary window to discover the monitor DPI for the initial size.
  const int logical_width = options.width;
  const int logical_height = options.height;
  POINT origin{0, 0};
  if (options.x != CW_USEDEFAULT) origin.x = options.x;
  if (options.y != CW_USEDEFAULT) origin.y = options.y;
  HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
  {
    UINT dpi_x = 96;
    UINT dpi_y = 96;
    const auto get_dpi = reinterpret_cast<HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*)>(
        GetProcAddress(GetModuleHandleW(L"shcore.dll"), "GetDpiForMonitor"));
    if (get_dpi != nullptr) get_dpi(monitor, 0, &dpi_x, &dpi_y);
    dpi_ = dpi_x;
    scale_factor_ = static_cast<double>(dpi_) / 96.0;
  }

  width_ = static_cast<int>(logical_width * scale_factor_);
  height_ = static_cast<int>(logical_height * scale_factor_);

  DWORD style = WS_OVERLAPPEDWINDOW;
  if (!options.resizable) style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (!options.decorations) style = WS_POPUP;
  if (!options.minimizable) style &= ~WS_MINIMIZEBOX;
  if (!options.closable) style &= ~WS_SYSMENU;

  DWORD ex_style = WS_EX_APPWINDOW;
  if (options.always_on_top) ex_style |= WS_EX_TOPMOST;
  if (options.transparent) ex_style |= WS_EX_LAYERED;
  if (options.skip_taskbar) ex_style &= ~WS_EX_APPWINDOW;

  RECT rect{0, 0, width_, height_};
  AdjustWindowRectExForDpi(&rect, style, FALSE, ex_style, dpi_);

  int x = options.x == CW_USEDEFAULT ? CW_USEDEFAULT : static_cast<int>(options.x * scale_factor_);
  int y = options.y == CW_USEDEFAULT ? CW_USEDEFAULT : static_cast<int>(options.y * scale_factor_);

  hwnd_ = CreateWindowExW(ex_style, kWindowClassName, options.title.c_str(), style, x, y,
                          rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
                          GetModuleHandleW(nullptr), this);
  if (hwnd_ == nullptr) {
    return unexpected(Error::window("failed to create a native window"));
  }

  resizable_ = options.resizable;
  decorations_ = options.decorations;
  always_on_top_ = options.always_on_top;
  theme_ = options.theme;
  skip_taskbar_ = options.skip_taskbar;

  apply_theme();
  set_webview_bounds();
  set_size_limits(static_cast<int>(options.min_width), static_cast<int>(options.min_height),
                  static_cast<int>(options.max_width), static_cast<int>(options.max_height));

  if (options.center) center();
  if (options.maximized) ShowWindow(hwnd_, SW_MAXIMIZE);
  if (options.visible) {
    ShowWindow(hwnd_, options.focused ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (options.focused) SetForegroundWindow(hwnd_);
  } else {
    ShowWindow(hwnd_, SW_HIDE);
  }

  if (options.fullscreen) set_fullscreen(true);

  (void)web_options;
  return {};
}

void WindowImpl::set_size_limits(int min_width, int min_height, int max_width, int max_height) {
  if (hwnd_ == nullptr) return;
  DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
  DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
  auto to_frame = [&](int width, int height, POINT& out) {
    RECT rect{0, 0, width, height};
    AdjustWindowRectExForDpi(&rect, style, FALSE, ex_style, dpi_);
    out.x = rect.right - rect.left;
    out.y = rect.bottom - rect.top;
  };
  if (min_width > 0 || min_height > 0) {
    to_frame(min_width, min_height, min_tracking_size_);
    min_tracking_set_ = true;
  }
  if (max_width > 0 || max_height > 0) {
    to_frame(max_width, max_height, max_tracking_size_);
    max_tracking_set_ = true;
  }
}

void WindowImpl::destroy() {
  webview_ = nullptr;
  if (hwnd_ != nullptr && IsWindow(hwnd_)) {
    destroy_requested_ = true;
    DestroyWindow(hwnd_);
  }
  hwnd_ = nullptr;
}

void WindowImpl::force_destroy() {
  if (hwnd_ != nullptr && IsWindow(hwnd_)) {
    destroy_requested_ = true;
    DestroyWindow(hwnd_);
  }
}

void WindowImpl::request_close() {
  if (hwnd_ == nullptr || !IsWindow(hwnd_)) return;
  if (owner_ != nullptr) {
    CloseRequestApi api;
    WindowEvent event;
    event.kind = WindowEventKind::CloseRequested;
    event.close_api = &api;
    owner_->handle_window_event(event);
    if (api.is_prevented()) return;
  }
  DestroyWindow(hwnd_);
}

void WindowImpl::set_webview_bounds() {
  if (webview_ == nullptr || hwnd_ == nullptr) return;
  RECT client{};
  GetClientRect(hwnd_, &client);
  webview_->set_bounds(0, 0, client.right - client.left, client.bottom - client.top);
}

void WindowImpl::set_title(const std::wstring& title) {
  if (hwnd_ != nullptr) SetWindowTextW(hwnd_, title.c_str());
}

std::wstring WindowImpl::title() const {
  if (hwnd_ == nullptr) return {};
  const int length = GetWindowTextLengthW(hwnd_);
  std::wstring out(static_cast<std::size_t>(length) + 1, L'\0');
  GetWindowTextW(hwnd_, out.data(), length + 1);
  out.resize(static_cast<std::size_t>(length));
  return out;
}

void WindowImpl::set_size(int width, int height) {
  if (hwnd_ == nullptr) return;
  RECT rect{0, 0, width, height};
  DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE));
  DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE));
  AdjustWindowRectExForDpi(&rect, style, FALSE, ex_style, dpi_);
  SetWindowPos(hwnd_, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

PhysicalSize WindowImpl::inner_size() const {
  if (hwnd_ == nullptr) return {};
  RECT client{};
  GetClientRect(hwnd_, &client);
  return PhysicalSize{static_cast<std::uint32_t>(client.right - client.left),
                      static_cast<std::uint32_t>(client.bottom - client.top)};
}

PhysicalSize WindowImpl::outer_size() const {
  if (hwnd_ == nullptr) return {};
  RECT rect{};
  GetWindowRect(hwnd_, &rect);
  return PhysicalSize{static_cast<std::uint32_t>(rect.right - rect.left),
                      static_cast<std::uint32_t>(rect.bottom - rect.top)};
}

void WindowImpl::set_position(int x, int y) {
  if (hwnd_ == nullptr) return;
  SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

PhysicalPosition WindowImpl::outer_position() const {
  if (hwnd_ == nullptr) return {};
  RECT rect{};
  GetWindowRect(hwnd_, &rect);
  return PhysicalPosition{rect.left, rect.top};
}

void WindowImpl::set_resizable(bool resizable) {
  if (hwnd_ == nullptr) return;
  LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
  if (resizable) {
    style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
  } else {
    style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
  }
  SetWindowLongPtrW(hwnd_, GWL_STYLE, style);
  SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  resizable_ = resizable;
}

bool WindowImpl::is_resizable() const { return resizable_; }

void WindowImpl::set_decorations(bool decorations) {
  if (hwnd_ == nullptr) return;
  LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
  if (decorations) {
    style |= WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    if (resizable_) style |= WS_THICKFRAME;
  } else {
    style &= ~(WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME);
  }
  SetWindowLongPtrW(hwnd_, GWL_STYLE, style);
  SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  decorations_ = decorations;
}

bool WindowImpl::is_decorated() const { return decorations_; }

void WindowImpl::set_always_on_top(bool value) {
  if (hwnd_ == nullptr) return;
  SetWindowPos(hwnd_, value ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  always_on_top_ = value;
}

bool WindowImpl::is_always_on_top() const { return always_on_top_; }

void WindowImpl::set_fullscreen(bool fullscreen) {
  if (hwnd_ == nullptr) return;
  if (fullscreen) {
    GetWindowRect(hwnd_, &restore_rect_);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info);
    SetWindowLongPtrW(hwnd_, GWL_STYLE, GetWindowLongPtrW(hwnd_, GWL_STYLE) & ~WS_OVERLAPPEDWINDOW);
    SetWindowPos(hwnd_, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top,
                 info.rcMonitor.right - info.rcMonitor.left,
                 info.rcMonitor.bottom - info.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
  } else {
    SetWindowLongPtrW(hwnd_, GWL_STYLE, GetWindowLongPtrW(hwnd_, GWL_STYLE) | WS_OVERLAPPEDWINDOW);
    SetWindowPos(hwnd_, nullptr, restore_rect_.left, restore_rect_.top,
                 restore_rect_.right - restore_rect_.left, restore_rect_.bottom - restore_rect_.top,
                 SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
  }
  fullscreen_ = fullscreen;
}

bool WindowImpl::is_fullscreen() const { return fullscreen_; }

void WindowImpl::set_maximized(bool maximized) {
  if (hwnd_ == nullptr) return;
  ShowWindow(hwnd_, maximized ? SW_MAXIMIZE : SW_RESTORE);
  maximized_ = maximized;
}

bool WindowImpl::is_maximized() const { return hwnd_ != nullptr && IsZoomed(hwnd_) != FALSE; }

void WindowImpl::set_minimized(bool minimized) {
  if (hwnd_ == nullptr) return;
  ShowWindow(hwnd_, minimized ? SW_MINIMIZE : SW_RESTORE);
}

bool WindowImpl::is_minimized() const { return hwnd_ != nullptr && IsIconic(hwnd_) != FALSE; }

void WindowImpl::set_visible(bool visible) {
  if (hwnd_ == nullptr) return;
  ShowWindow(hwnd_, visible ? SW_SHOW : SW_HIDE);
}

bool WindowImpl::is_visible() const { return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE; }

void WindowImpl::set_focus() {
  if (hwnd_ == nullptr) return;
  SetForegroundWindow(hwnd_);
  SetFocus(hwnd_);
}

void WindowImpl::set_skip_taskbar(bool skip) {
  if (hwnd_ == nullptr) return;
  LONG_PTR ex_style = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
  ex_style = skip ? (ex_style | WS_EX_TOOLWINDOW) : (ex_style & ~WS_EX_TOOLWINDOW);
  SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex_style);
  ShowWindow(hwnd_, SW_HIDE);
  ShowWindow(hwnd_, SW_SHOW);
  skip_taskbar_ = skip;
}

void WindowImpl::set_theme(Theme theme) {
  theme_ = theme;
  apply_theme();
}

Theme WindowImpl::theme() const { return theme_; }

void WindowImpl::apply_theme() {
  if (hwnd_ == nullptr) return;
  BOOL dark = FALSE;
  if (theme_ == Theme::Dark) {
    dark = TRUE;
  } else if (theme_ == Theme::Auto) {
    DWORD value = 1;
    DWORD size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    dark = value == 0 ? TRUE : FALSE;
  }
  const DWORD attribute = 20;  // DWMWA_USE_IMMERSIVE_DARK_MODE
  DwmSetWindowAttribute(hwnd_, attribute, &dark, sizeof(dark));
  const COLORREF color = dark ? RGB(32, 32, 32) : RGB(243, 243, 243);
  DwmSetWindowAttribute(hwnd_, 35 /* DWMWA_CAPTION_COLOR */, &color, sizeof(color));
}

void WindowImpl::center() {
  if (hwnd_ == nullptr) return;
  RECT rect{};
  GetWindowRect(hwnd_, &rect);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info);
  const int width = rect.right - rect.left;
  const int height = rect.bottom - rect.top;
  const int x = info.rcWork.left + ((info.rcWork.right - info.rcWork.left) - width) / 2;
  const int y = info.rcWork.top + ((info.rcWork.bottom - info.rcWork.top) - height) / 2;
  SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void WindowImpl::start_dragging() {
  if (hwnd_ == nullptr) return;
  ReleaseCapture();
  SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, 0);
}

void WindowImpl::on_dpi_changed(UINT dpi) {
  dpi_ = dpi;
  scale_factor_ = static_cast<double>(dpi) / 96.0;
}

LRESULT CALLBACK WindowImpl::WndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  WindowImpl* self = reinterpret_cast<WindowImpl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_NCCREATE) {
    auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    self = static_cast<WindowImpl*>(create->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
  }
  if (self != nullptr) {
    self->hwnd_ = hwnd;
    return self->handle_message(message, wparam, lparam);
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT WindowImpl::handle_message(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_SIZE: {
      if (webview_ != nullptr) set_webview_bounds();
      if (wparam != SIZE_MINIMIZED && owner_ != nullptr) {
        WindowEvent event;
        event.kind = WindowEventKind::Resized;
        event.size = PhysicalSize{static_cast<std::uint32_t>(LOWORD(lparam)),
                                  static_cast<std::uint32_t>(HIWORD(lparam))};
        owner_->handle_window_event(event);
      }
      return 0;
    }
    case WM_MOVE: {
      if (owner_ != nullptr) {
        RECT rect{};
        GetWindowRect(hwnd_, &rect);
        WindowEvent event;
        event.kind = WindowEventKind::Moved;
        event.position = PhysicalPosition{rect.left, rect.top};
        owner_->handle_window_event(event);
      }
      return 0;
    }
    case WM_DPICHANGED: {
      on_dpi_changed(HIWORD(wparam));
      auto* suggested = reinterpret_cast<RECT*>(lparam);
      SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                   suggested->right - suggested->left, suggested->bottom - suggested->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      if (owner_ != nullptr) {
        WindowEvent event;
        event.kind = WindowEventKind::ScaleFactorChanged;
        event.scale_factor = scale_factor_;
        owner_->handle_window_event(event);
      }
      return 0;
    }
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      if (min_tracking_set_) {
        info->ptMinTrackSize = min_tracking_size_;
      }
      if (max_tracking_set_) {
        info->ptMaxTrackSize = max_tracking_size_;
      }
      return 0;
    }
    case WM_ACTIVATE: {
      if (owner_ != nullptr && (wparam == WA_ACTIVE || wparam == WA_CLICKACTIVE)) {
        WindowEvent event;
        event.kind = WindowEventKind::Focused;
        event.focused = true;
        owner_->handle_window_event(event);
      }
      return 0;
    }
    case WM_CLOSE: {
      request_close();
      return 0;
    }
    case WM_DESTROY: {
      webview_ = nullptr;
      if (owner_ != nullptr) {
        WindowEvent event;
        event.kind = WindowEventKind::Destroyed;
        owner_->handle_window_event(event);
      }
      hwnd_ = nullptr;
      return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_APP + 0x42: {
      set_webview_bounds();
      return 0;
    }
    default: break;
  }
  return DefWindowProcW(hwnd_, message, wparam, lparam);
}

// ---------------------------------------------------------------------------
// WebViewHost
// ---------------------------------------------------------------------------

class WebViewHost::Impl {
 public:
  Impl(WebViewHost* owner, WebviewCore* core) : owner_(owner), core_(core) {}
  ~Impl() { close(); }

  Result<void> create(HWND parent, const WebViewOptions& options);
  void close();

  void set_bounds(int x, int y, int width, int height) {
    if (controller_ != nullptr) {
      RECT rect{x, y, x + width, y + height};
      controller_->put_Bounds(rect);
    }
  }

  void eval(const std::string& js) {
    if (webview_ == nullptr) return;
    auto handler = Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
        [](HRESULT hr, LPCWSTR result) -> HRESULT {
          logger()->debug("ExecuteScript hr=0x{:08x} result={}", static_cast<unsigned>(hr),
                          result != nullptr ? wide_to_utf8(result) : "<null>");
          return S_OK;
        });
    const std::wstring wide = utf8_to_wide(js);
    const HRESULT hr = webview_->ExecuteScript(wide.c_str(), handler.Get());
    logger()->debug("ExecuteScript call hr=0x{:08x} len={}", static_cast<unsigned>(hr),
                    wide.size());
  }

  void post_json(const std::string& json) {
    if (webview_ != nullptr) webview_->PostWebMessageAsJson(utf8_to_wide(json).c_str());
  }

  void navigate(const std::string& url) {
    if (webview_ != nullptr) webview_->Navigate(utf8_to_wide(url).c_str());
  }

  void add_script(const std::string& script) {
    if (webview_ == nullptr) return;
    auto completed = std::make_shared<std::atomic<bool>>(false);
    HRESULT hr = webview_->AddScriptToExecuteOnDocumentCreated(
        utf8_to_wide(script).c_str(),
        Callback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler>(
            [completed](HRESULT, LPCWSTR) -> HRESULT {
              completed->store(true);
              return S_OK;
            })
            .Get());
    if (SUCCEEDED(hr)) {
      pump_until([&] { return completed->load(); }, 5000);
    }
  }

  ComPtr<ICoreWebView2Environment> environment_;
  ComPtr<ICoreWebView2Controller> controller_;
  ComPtr<ICoreWebView2> webview_;
  ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> devtools_receiver_;

 private:
  bool handle_web_resource(ICoreWebView2WebResourceRequestedEventArgs* args);
  void attach_handlers();

  WebViewHost* owner_;
  WebviewCore* core_;
  HWND parent_ = nullptr;

 public:
  bool ready_ = false;
  EventRegistrationToken token_message_{};
  EventRegistrationToken token_navigation_starting_{};
  EventRegistrationToken token_navigation_completed_{};
  EventRegistrationToken token_web_resource_{};
  EventRegistrationToken token_new_window_{};
};

Result<void> WebViewHost::Impl::create(HWND parent, const WebViewOptions& options) {
  parent_ = parent;

  // Shared environment for the process (one browser process group).
  static ComPtr<ICoreWebView2Environment> environment;
  static std::mutex environment_mutex;
  static HRESULT environment_result = S_OK;

  if (environment == nullptr) {
    std::lock_guard<std::mutex> lock(environment_mutex);
    if (environment == nullptr) {
      auto done = std::make_shared<std::atomic<bool>>(false);
      HRESULT create_result = S_OK;
      auto handler = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [&](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
            environment_result = result;
            if (SUCCEEDED(result) && env != nullptr) {
              environment = env;
            }
            done->store(true);
            return result;
          });
      const std::wstring user_data =
          options.user_data_directory.empty() ? L"" : options.user_data_directory;
      create_result = CreateCoreWebView2EnvironmentWithOptions(
          nullptr, user_data.empty() ? nullptr : user_data.c_str(), nullptr, handler.Get());
      if (FAILED(create_result)) {
        return unexpected(Error::webview("WebView2 runtime is not installed (error " +
                                         std::to_string(create_result) + ")"));
      }
      if (!pump_until([&] { return done->load(); }, 20000) || FAILED(environment_result) ||
          environment == nullptr) {
        return unexpected(Error::webview("failed to create the WebView2 environment"));
      }
    }
  }

  environment_ = environment;

  auto done = std::make_shared<std::atomic<bool>>(false);
  HRESULT controller_result = S_OK;
  auto handler = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
      [&](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
        controller_result = result;
        if (SUCCEEDED(result) && controller != nullptr) {
          controller_ = controller;
          controller_->get_CoreWebView2(&webview_);
        }
        done->store(true);
        return result;
      });

  HRESULT hr = environment_->CreateCoreWebView2Controller(parent_, handler.Get());
  if (FAILED(hr)) {
    return unexpected(Error::webview("failed to create the WebView2 controller"));
  }
  if (!pump_until([&] { return done->load(); }, 20000) || FAILED(controller_result) ||
      webview_ == nullptr) {
    return unexpected(Error::webview("timed out creating the WebView2 controller"));
  }

  controller_->put_IsVisible(TRUE);
  {
    ComPtr<ICoreWebView2Controller3> controller3;
    if (SUCCEEDED(controller_.As(&controller3)) && controller3 != nullptr) {
      controller3->put_ShouldDetectMonitorScaleChanges(TRUE);
    }
  }
  if (options.transparent) {
    ComPtr<ICoreWebView2Controller2> controller2;
    if (SUCCEEDED(controller_.As(&controller2)) && controller2 != nullptr) {
      COREWEBVIEW2_COLOR color{0, 0, 0, 0};
      controller2->put_DefaultBackgroundColor(color);
    }
  }

  ComPtr<ICoreWebView2Settings> settings;
  if (SUCCEEDED(webview_->get_Settings(&settings)) && settings != nullptr) {
    settings->put_AreDefaultContextMenusEnabled(TRUE);
    settings->put_IsStatusBarEnabled(FALSE);
    settings->put_AreDevToolsEnabled(options.devtools ? TRUE : FALSE);
    settings->put_IsZoomControlEnabled(options.zoom_hotkeys ? TRUE : FALSE);
    ComPtr<ICoreWebView2Settings3> settings3;
    if (SUCCEEDED(settings.As(&settings3)) && settings3 != nullptr) {
      settings3->put_AreBrowserAcceleratorKeysEnabled(TRUE);
    }
  }

  attach_handlers();
  if (!options.user_agent.empty()) {
    ComPtr<ICoreWebView2Settings2> settings2;
    if (SUCCEEDED(settings.As(&settings2)) && settings2 != nullptr) {
      settings2->put_UserAgent(utf8_to_wide(options.user_agent).c_str());
    }
  }
  if (options.zoom_factor != 1.0) {
    controller_->put_ZoomFactor(options.zoom_factor);
  }

  RECT client{};
  GetClientRect(parent_, &client);
  set_bounds(0, 0, client.right - client.left, client.bottom - client.top);

  ready_ = true;
  return {};
}

void WebViewHost::Impl::attach_handlers() {
  webview_->add_WebMessageReceived(
      Callback<ICoreWebView2WebMessageReceivedEventHandler>(
          [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
            LPWSTR message = nullptr;
            const HRESULT as_string = args->TryGetWebMessageAsString(&message);
            logger()->debug("WebMessageReceived: string hr=0x{:08x}",
                            static_cast<unsigned>(as_string));
            if (SUCCEEDED(as_string) && message != nullptr) {
              if (core_ != nullptr && core_->app != nullptr) {
                core_->app->handle_ipc_message(core_->shared_from_this(), wide_to_utf8(message));
              }
              CoTaskMemFree(message);
              return S_OK;
            }
            LPWSTR json = nullptr;
            if (SUCCEEDED(args->get_WebMessageAsJson(&json)) && json != nullptr) {
              if (core_ != nullptr && core_->app != nullptr) {
                core_->app->handle_ipc_message(core_->shared_from_this(), wide_to_utf8(json));
              }
              CoTaskMemFree(json);
            }
            return S_OK;
          })
          .Get(),
      &token_message_);

  webview_->add_NavigationStarting(
      Callback<ICoreWebView2NavigationStartingEventHandler>(
          [this](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
            LPWSTR uri = nullptr;
            args->get_Uri(&uri);
            const std::string url = uri != nullptr ? wide_to_utf8(uri) : std::string();
            if (uri != nullptr) CoTaskMemFree(uri);
            logger()->debug("navigation starting: {}", url);
            if (core_ != nullptr) {
              if (!core_->handle_navigation(url)) {
                args->put_Cancel(TRUE);
                return S_OK;
              }
              core_->handle_page_load(url, PageLoadPayload::Event::Started);
            }
            return S_OK;
          })
          .Get(),
      &token_navigation_starting_);

  webview_->add_NavigationCompleted(
      Callback<ICoreWebView2NavigationCompletedEventHandler>(
          [this](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
            LPWSTR uri = nullptr;
            if (webview_ != nullptr) webview_->get_Source(&uri);
            const std::string url = uri != nullptr ? wide_to_utf8(uri) : std::string();
            if (uri != nullptr) CoTaskMemFree(uri);
            logger()->debug("navigation completed: {}", url);
            if (core_ != nullptr) {
              core_->current_url = url;
              core_->handle_page_load(url, PageLoadPayload::Event::Finished);
            }
            return S_OK;
          })
          .Get(),
      &token_navigation_completed_);

  webview_->add_WebResourceRequested(
      Callback<ICoreWebView2WebResourceRequestedEventHandler>(
          [this](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
            handle_web_resource(args);
            return S_OK;
          })
          .Get(),
      &token_web_resource_);

  webview_->add_NewWindowRequested(
      Callback<ICoreWebView2NewWindowRequestedEventHandler>(
          [this](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
            args->put_Handled(TRUE);
            LPWSTR uri = nullptr;
            args->get_Uri(&uri);
            if (uri != nullptr && webview_ != nullptr) {
              webview_->Navigate(uri);
              CoTaskMemFree(uri);
            }
            return S_OK;
          })
          .Get(),
      &token_new_window_);

  // Serve assets from the in-memory resolver and custom schemes.
  webview_->AddWebResourceRequestedFilter(L"https://tauri.localhost/*",
                                          COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
  webview_->AddWebResourceRequestedFilter(L"http://tauri.localhost/*",
                                          COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
  if (core_ != nullptr && core_->app != nullptr) {
    for (const auto& [scheme, handler] : core_->app->uri_scheme_protocols) {
      const std::wstring filter = L"https://" + utf8_to_wide(scheme) + L".localhost/*";
      webview_->AddWebResourceRequestedFilter(filter.c_str(),
                                              COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    }
  }
}

bool WebViewHost::Impl::handle_web_resource(ICoreWebView2WebResourceRequestedEventArgs* args) {
  ComPtr<ICoreWebView2WebResourceRequest> request;
  if (FAILED(args->get_Request(&request)) || request == nullptr) return false;
  LPWSTR uri_raw = nullptr;
  request->get_Uri(&uri_raw);
  const std::string uri = uri_raw != nullptr ? wide_to_utf8(uri_raw) : std::string();
  if (uri_raw != nullptr) CoTaskMemFree(uri_raw);

  const auto scheme_end = uri.find("://");
  if (scheme_end == std::string::npos) return false;
  const std::string scheme = uri.substr(0, scheme_end);
  const std::string rest = uri.substr(scheme_end + 3);
  const auto path_start = rest.find('/');
  const std::string host = path_start == std::string::npos ? rest : rest.substr(0, path_start);
  std::string path = path_start == std::string::npos ? "/" : rest.substr(path_start);
  const auto query = path.find('?');
  if (query != std::string::npos) path.resize(query);
  path = percent_decode(path);
  if (path.empty() || path == "/") path = "/index.html";

  unsigned status = 404;
  std::string mime = "text/plain";
  std::string body = "Not Found";
  std::string extra_headers;

  if (host == "tauri.localhost" && core_ != nullptr && core_->app != nullptr) {
    std::string rel = path;
    if (!rel.empty() && rel.front() == '/') rel.erase(0, 1);
    if (auto asset = core_->app->assets.get(rel)) {
      status = 200;
      mime = std::string(asset->mime);
      body = std::string(asset->bytes);
    }
  } else {
    const std::string suffix = ".localhost";
    if (host.size() > suffix.size() &&
        host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0) {
      const std::string custom = host.substr(0, host.size() - suffix.size());
      if (core_ != nullptr && core_->app != nullptr) {
        auto it = core_->app->uri_scheme_protocols.find(custom);
        if (it != core_->app->uri_scheme_protocols.end()) {
          UriSchemeRequest scheme_request;
          scheme_request.uri = uri;
          scheme_request.path = path;
          LPWSTR method = nullptr;
          request->get_Method(&method);
          if (method != nullptr) {
            scheme_request.method = wide_to_utf8(method);
            CoTaskMemFree(method);
          }
          try {
            auto response = it->second(scheme_request);
            status = response.status;
            mime = response.mime;
            body = std::move(response.body);
            for (const auto& [key, value] : response.headers) {
              extra_headers += key + ": " + value + "\r\n";
            }
          } catch (const std::exception& error) {
            status = 500;
            body = error.what();
          }
        }
      }
    }
  }

  // Build an IStream over the response body.
  IStream* stream =
      SHCreateMemStream(reinterpret_cast<const BYTE*>(body.data()), static_cast<UINT>(body.size()));
  const std::string headers = "Content-Type: " + mime +
                              "\r\nAccess-Control-Allow-Origin: *\r\nCache-Control: no-cache\r\n" +
                              extra_headers;
  ComPtr<ICoreWebView2WebResourceResponse> response;
  HRESULT hr = environment_->CreateWebResourceResponse(stream, static_cast<int>(status),
                                                       status == 200 ? L"OK" : L"Not Found",
                                                       utf8_to_wide(headers).c_str(), &response);
  if (stream != nullptr) stream->Release();
  if (FAILED(hr) || response == nullptr) return false;
  logger()->debug("asset request {} -> {}", uri, status);
  args->put_Response(response.Get());
  return true;
}

void WebViewHost::Impl::close() {
  if (controller_ != nullptr) {
    controller_->Close();
    controller_ = nullptr;
  }
  webview_ = nullptr;
  environment_ = nullptr;
  ready_ = false;
}

// ---- WebViewHost public API ------------------------------------------------

WebViewHost::WebViewHost(WebviewCore* owner) : owner_(owner), impl_(new Impl(this, owner)) {}

WebViewHost::~WebViewHost() = default;

Result<void> WebViewHost::create(HWND parent, const WindowOptions&, const WebViewOptions& options) {
  parent_ = parent;
  auto result = impl_->create(parent, options);
  if (result) ready_ = true;
  return result;
}

void WebViewHost::destroy() { impl_->close(); }

void WebViewHost::set_bounds(int x, int y, int width, int height) {
  impl_->set_bounds(x, y, width, height);
}

void WebViewHost::set_visible(bool visible) {
  if (impl_->controller_ != nullptr) impl_->controller_->put_IsVisible(visible ? TRUE : FALSE);
}

void WebViewHost::navigate(const std::string& url) {
  if (!impl_->ready_) {
    if (owner_ != nullptr) owner_->current_url = url;
    return;
  }
  impl_->navigate(url);
}

void WebViewHost::navigate_to_string(const std::string& html) {
  if (impl_->webview_ != nullptr) {
    impl_->webview_->NavigateToString(utf8_to_wide(html).c_str());
  }
}

void WebViewHost::eval(const std::string& js) { impl_->eval(js); }

void WebViewHost::post_json(const std::string& json) { impl_->post_json(json); }

void WebViewHost::reload() {
  if (impl_->webview_ != nullptr) impl_->webview_->Reload();
}

std::string WebViewHost::url() const {
  if (impl_->webview_ == nullptr) return {};
  LPWSTR uri = nullptr;
  impl_->webview_->get_Source(&uri);
  std::string out = uri != nullptr ? wide_to_utf8(uri) : std::string();
  if (uri != nullptr) CoTaskMemFree(uri);
  return out;
}

void WebViewHost::open_devtools() {
  if (impl_->webview_ != nullptr) impl_->webview_->OpenDevToolsWindow();
}

void WebViewHost::close_devtools() {
  // WebView2 does not expose a programmatic DevTools close; focusing the
  // page dismisses the docked window.
  if (parent_ != nullptr) SetFocus(parent_);
}

void WebViewHost::set_zoom(double factor) {
  if (impl_->controller_ != nullptr) impl_->controller_->put_ZoomFactor(factor);
}

double WebViewHost::zoom() const {
  double factor = 1.0;
  if (impl_->controller_ != nullptr) impl_->controller_->get_ZoomFactor(&factor);
  return factor;
}

void WebViewHost::print() {
  if (impl_->webview_ != nullptr) {
    impl_->webview_->ExecuteScript(L"window.print()", nullptr);
  }
}

void WebViewHost::clear_browsing_data() {
  if (impl_->webview_ != nullptr) {
    impl_->webview_->CallDevToolsProtocolMethod(L"Network.clearBrowserCache", L"{}", nullptr);
  }
}

void WebViewHost::add_initialization_script(const std::string& script) {
  impl_->add_script(script);
}

void WebViewHost::flush_pending_scripts() {
  if (owner_ == nullptr) return;
  std::vector<std::string> scripts;
  {
    std::lock_guard<std::mutex> lock(owner_->mutex);
    scripts.swap(owner_->pending_scripts);
  }
  for (const auto& script : scripts) impl_->eval(script);
}

}  // namespace tauri::detail
