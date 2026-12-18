// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Win32 event loop, window and WebView2 host.

#include "runtime.hpp"

#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <spdlog/spdlog.h>
#include <winhttp.h>
#include <wrl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <type_traits>
#include <vector>

#include "../../core/internal.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"
#include "ui.hpp"
#include "utf.hpp"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace tauri::detail {
namespace {

constexpr wchar_t kWindowClassName[] = L"TauriCppWindow";
constexpr wchar_t kTaskClassName[] = L"TauriCppTaskWindow";
constexpr UINT kTaskMessage = WM_APP + 0x41;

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
      if (translate_menu_accelerator(&msg)) continue;
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    Sleep(1);
  }
  return true;
}

/// HRESULT as `0x80004005`, for error messages. The creation callbacks report
/// the real failure code; without it every failure reads as a timeout.
std::string hresult_text(HRESULT hr) {
  std::ostringstream out;
  out << "0x" << std::hex << std::uppercase << static_cast<std::make_unsigned_t<HRESULT>>(hr);
  return out.str();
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

std::wstring default_user_data_directory(const std::string& app_identifier) {
  wchar_t buffer[MAX_PATH * 2]{};
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH * 2);
  std::filesystem::path base;
  if (length > 0 && length < MAX_PATH * 2) {
    base = std::filesystem::path(buffer);
  } else {
    base = std::filesystem::temp_directory_path();
  }
  const std::string name = app_identifier.empty() ? "tauri-cpp" : app_identifier;
  base /= utf8_to_wide(name);
  std::error_code error;
  std::filesystem::create_directories(base, error);
  return base.wstring();
}

}  // namespace

// ---------------------------------------------------------------------------
// Platform helpers
// ---------------------------------------------------------------------------

std::filesystem::path executable_path() {
  wchar_t buffer[MAX_PATH * 2]{};
  const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH * 2);
  if (length == 0) return std::filesystem::current_path();
  return std::filesystem::path(std::wstring(buffer, length));
}

void restart_process() {
  wchar_t module[MAX_PATH * 2]{};
  GetModuleFileNameW(nullptr, module, MAX_PATH * 2);
  std::wstring command_line = GetCommandLineW();
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (CreateProcessW(module, command_line.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP,
                     nullptr, nullptr, &startup, &process)) {
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
  }
}

const char* default_asset_origin() { return "https://tauri.localhost/"; }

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
    if (translate_menu_accelerator(&msg)) continue;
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

Result<void> WindowImpl::create(WebviewCore* owner, const WindowOptions& options) {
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

  POINT origin{0, 0};
  if (options.x.has_value()) origin.x = *options.x;
  if (options.y.has_value()) origin.y = *options.y;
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

  width_ = static_cast<int>(options.width * scale_factor_);
  height_ = static_cast<int>(options.height * scale_factor_);

  DWORD style = WS_OVERLAPPEDWINDOW;
  if (!options.resizable) style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
  if (!options.decorations) style = WS_POPUP;
  if (!options.minimizable) style &= ~WS_MINIMIZEBOX;
  if (!options.closable) style &= ~WS_SYSMENU;
  if (!options.maximizable) style &= ~WS_MAXIMIZEBOX;

  DWORD ex_style = WS_EX_APPWINDOW;
  if (options.always_on_top) ex_style |= WS_EX_TOPMOST;
  if (options.transparent) ex_style |= WS_EX_LAYERED;
  if (options.skip_taskbar) ex_style &= ~WS_EX_APPWINDOW;

  RECT rect{0, 0, width_, height_};
  AdjustWindowRectExForDpi(&rect, style, FALSE, ex_style, dpi_);

  int x = options.x.has_value() ? static_cast<int>(*options.x * scale_factor_) : CW_USEDEFAULT;
  int y = options.y.has_value() ? static_cast<int>(*options.y * scale_factor_) : CW_USEDEFAULT;

  hwnd_ = CreateWindowExW(ex_style, kWindowClassName, utf8_to_wide(options.title).c_str(), style, x,
                          y, rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr,
                          GetModuleHandleW(nullptr), this);
  if (hwnd_ == nullptr) {
    return unexpected(Error::window("failed to create a native window"));
  }
  register_window_for_ui(hwnd_);
  apply_menu_to_window(hwnd_);

  resizable_ = options.resizable;
  decorations_ = options.decorations;
  always_on_top_ = options.always_on_top;
  theme_ = options.theme;
  skip_taskbar_ = options.skip_taskbar;

  set_size_limits(options.min_width, options.min_height, options.max_width, options.max_height);
  apply_theme();
  set_webview_bounds();

  if (options.center) center();
  if (options.maximized) ShowWindow(hwnd_, SW_MAXIMIZE);
  if (options.visible) {
    ShowWindow(hwnd_, options.focused ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (options.focused) SetForegroundWindow(hwnd_);
  } else {
    ShowWindow(hwnd_, SW_HIDE);
  }

  if (options.fullscreen) set_fullscreen(true);
  return {};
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

void WindowImpl::set_title(const std::string& title) {
  if (hwnd_ != nullptr) SetWindowTextW(hwnd_, utf8_to_wide(title).c_str());
}

std::string WindowImpl::title() const {
  if (hwnd_ == nullptr) return {};
  const int length = GetWindowTextLengthW(hwnd_);
  std::wstring out(static_cast<std::size_t>(length) + 1, L'\0');
  GetWindowTextW(hwnd_, out.data(), length + 1);
  out.resize(static_cast<std::size_t>(length));
  return wide_to_utf8(out);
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

PhysicalPosition WindowImpl::inner_position() const {
  if (hwnd_ == nullptr) return {};
  POINT origin{0, 0};
  ClientToScreen(hwnd_, &origin);
  return PhysicalPosition{origin.x, origin.y};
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

void WindowImpl::set_background_color(const std::string& color) {
  (void)color;
  // The WebView2 controller owns the client area background.
}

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
      if (min_tracking_set_) info->ptMinTrackSize = min_tracking_size_;
      if (max_tracking_set_) info->ptMaxTrackSize = max_tracking_size_;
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
    case WM_CLOSE: request_close(); return 0;
    case WM_DESTROY: {
      unregister_window_for_ui(hwnd_);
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
    if (FAILED(hr)) {
      logger()->error("ExecuteScript failed: 0x{:08x}", static_cast<unsigned>(hr));
    }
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

  HWND parent_ = nullptr;
  bool ready_ = false;
  EventRegistrationToken token_message_{};
  EventRegistrationToken token_navigation_starting_{};
  EventRegistrationToken token_navigation_completed_{};
  EventRegistrationToken token_web_resource_{};
  EventRegistrationToken token_new_window_{};

 private:
  bool handle_web_resource(ICoreWebView2WebResourceRequestedEventArgs* args);
  void attach_handlers();

  WebViewHost* owner_;
  WebviewCore* core_;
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
      auto handler = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [&](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
            environment_result = result;
            if (SUCCEEDED(result) && env != nullptr) {
              environment = env;
            }
            done->store(true);
            return result;
          });

      std::wstring user_data;
      if (!options.data_directory.empty()) {
        user_data = utf8_to_wide(options.data_directory);
      } else {
        user_data = default_user_data_directory(options.app_identifier);
      }

      HRESULT create_result = CreateCoreWebView2EnvironmentWithOptions(nullptr, user_data.c_str(),
                                                                       nullptr, handler.Get());
      if (FAILED(create_result)) {
        return unexpected(Error::webview("WebView2 runtime is not installed (error " +
                                         std::to_string(create_result) + ")"));
      }
      if (!pump_until([&] { return done->load(); }, 20000)) {
        return unexpected(Error::webview("timed out creating the WebView2 environment"));
      }
      if (FAILED(environment_result) || environment == nullptr) {
        return unexpected(Error::webview("creating the WebView2 environment failed (" +
                                         hresult_text(environment_result) + ")"));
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
  if (!pump_until([&] { return done->load(); }, 20000)) {
    return unexpected(Error::webview("timed out creating the WebView2 controller"));
  }
  if (FAILED(controller_result) || webview_ == nullptr) {
    // A Windows service (session 0) has no desktop for the browser process to attach to; the
    // controller callback then completes almost immediately with an error instead of timing out.
    return unexpected(Error::webview("creating the WebView2 controller failed (" +
                                     hresult_text(controller_result) + ")"));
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
  if (!options.user_agent.empty()) {
    ComPtr<ICoreWebView2Settings2> settings2;
    if (SUCCEEDED(settings.As(&settings2)) && settings2 != nullptr) {
      settings2->put_UserAgent(utf8_to_wide(options.user_agent).c_str());
    }
  }
  if (options.zoom_factor != 1.0) {
    controller_->put_ZoomFactor(options.zoom_factor);
  }

  attach_handlers();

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
            if (core_ == nullptr || core_->app == nullptr) return S_OK;
            LPWSTR source = nullptr;
            if (FAILED(args->get_Source(&source)) || source == nullptr) return S_OK;
            const std::string origin = wide_to_utf8(source);
            CoTaskMemFree(source);
            if (!is_same_origin(origin, core_->current_url) &&
                !is_trusted_ipc_origin(origin, core_->app->config,
                                       core_->app->uri_scheme_protocols)) {
              logger()->warn("rejected IPC message from untrusted origin: {}", origin);
              return S_OK;
            }
            LPWSTR message = nullptr;
            const HRESULT as_string = args->TryGetWebMessageAsString(&message);
            logger()->debug("WebMessageReceived: hr=0x{:08x}", static_cast<unsigned>(as_string));
            std::string text;
            if (SUCCEEDED(as_string) && message != nullptr) {
              text = wide_to_utf8(message);
              CoTaskMemFree(message);
            } else {
              LPWSTR json = nullptr;
              if (SUCCEEDED(args->get_WebMessageAsJson(&json)) && json != nullptr) {
                text = wide_to_utf8(json);
                CoTaskMemFree(json);
              }
            }
            if (text.empty()) return S_OK;
            // Handle the message between message-loop iterations, not inside
            // this callback: WebView2 does not complete its own asynchronous
            // work (creating another controller, adding a script) while one of
            // its handlers has not returned, so a command that waits for it
            // would block until it times out.
            auto app = core_->app;
            auto self = core_->shared_from_this();
            EventLoop::instance().post(
                [app, self, text = std::move(text)] { app->handle_ipc_message(self, text); });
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
    std::string relative = path;
    if (!relative.empty() && relative.front() == '/') relative.erase(0, 1);
    if (auto asset = core_->app->assets.get(relative)) {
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

  if (core_ != nullptr && core_->app != nullptr) {
    body = apply_asset_csp(std::move(body), core_->app->config);
  }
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
  // Event registrations keep their callback objects (and therefore the raw
  // `this` captured below) alive. Detach them before releasing the COM objects
  // so a late event can never call into a destroyed Impl.
  if (webview_ != nullptr) {
    webview_->remove_WebMessageReceived(token_message_);
    webview_->remove_NavigationStarting(token_navigation_starting_);
    webview_->remove_NavigationCompleted(token_navigation_completed_);
    webview_->remove_WebResourceRequested(token_web_resource_);
    webview_->remove_NewWindowRequested(token_new_window_);
  }
  if (controller_ != nullptr) {
    controller_->Close();
    controller_ = nullptr;
  }
  webview_ = nullptr;
  environment_ = nullptr;
  ready_ = false;
  core_ = nullptr;
  owner_ = nullptr;
}

// ---- WebViewHost public API ------------------------------------------------

WebViewHost::WebViewHost(WebviewCore* owner) : owner_(owner), impl_(new Impl(this, owner)) {}

WebViewHost::~WebViewHost() = default;

Result<void> WebViewHost::create(WindowImpl* parent, const WebViewOptions& options) {
  if (parent == nullptr || !parent->is_valid()) {
    return unexpected(Error::window("cannot create a webview without a window"));
  }
  auto result = impl_->create(static_cast<HWND>(parent->native_handle()), options);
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
  if (impl_->parent_ != nullptr) SetFocus(impl_->parent_);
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
  if (impl_->webview_ != nullptr) impl_->webview_->ExecuteScript(L"window.print()", nullptr);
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

// ---------------------------------------------------------------------------
// Native dialogs, clipboard and shell
// ---------------------------------------------------------------------------

namespace {

std::vector<std::pair<std::wstring, std::wstring>> parse_filter_spec(const std::string& filters) {
  std::vector<std::pair<std::wstring, std::wstring>> result;
  std::size_t start = 0;
  while (start <= filters.size()) {
    const std::size_t end = filters.find(';', start);
    const std::string part =
        filters.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (!part.empty()) {
      const std::size_t colon = part.find(':');
      const std::string name = colon == std::string::npos ? part : part.substr(0, colon);
      const std::string extensions =
          colon == std::string::npos ? std::string() : part.substr(colon + 1);
      std::wstring patterns;
      std::size_t extension_start = 0;
      while (extension_start <= extensions.size()) {
        const std::size_t extension_end = extensions.find(',', extension_start);
        std::string extension = extensions.substr(
            extension_start, extension_end == std::string::npos ? std::string::npos
                                                                : extension_end - extension_start);
        if (!extension.empty()) {
          const std::size_t dot = extension.find('.');
          if (dot == 0 && extension.size() > 1) extension.erase(0, 1);
          if (!patterns.empty()) patterns += L';';
          patterns += L"*.";
          patterns += utf8_to_wide(extension);
        }
        if (extension_end == std::string::npos) break;
        extension_start = extension_end + 1;
      }
      if (patterns.empty()) patterns = L"*.*";
      result.emplace_back(utf8_to_wide(name.empty() ? "Files" : name), std::move(patterns));
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return result;
}

void apply_dialog_defaults(IFileDialog* dialog, const FileDialogOptions& options) {
  if (!options.title.empty()) dialog->SetTitle(utf8_to_wide(options.title).c_str());
  if (options.default_path.empty()) return;
  const std::filesystem::path path(utf8_to_wide(options.default_path));
  const std::wstring folder = path.parent_path().wstring();
  if (!folder.empty()) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
        item != nullptr) {
      dialog->SetFolder(item);
      item->Release();
    }
  }
  if (!options.directory && path.has_filename()) {
    dialog->SetFileName(path.filename().c_str());
  }
}

void apply_dialog_filters(IFileDialog* dialog, const FileDialogOptions& options,
                          std::vector<std::wstring>& names, std::vector<std::wstring>& patterns) {
  if (options.filters.empty()) return;
  auto parsed = parse_filter_spec(options.filters);
  if (parsed.empty()) return;
  names.reserve(parsed.size());
  patterns.reserve(parsed.size());
  for (const auto& [name, pattern] : parsed) {
    names.push_back(name);
    patterns.push_back(pattern);
  }
  std::vector<COMDLG_FILTERSPEC> specs;
  specs.reserve(parsed.size());
  for (std::size_t index = 0; index < parsed.size(); ++index) {
    specs.push_back(COMDLG_FILTERSPEC{names[index].c_str(), patterns[index].c_str()});
  }
  dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
}

}  // namespace

Result<FileDialogResult> dialog_open(const FileDialogOptions& options) {
  IFileOpenDialog* dialog = nullptr;
  HRESULT hr =
      CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
  if (FAILED(hr) || dialog == nullptr) {
    return unexpected(Error::runtime("failed to create the native open dialog"));
  }

  DWORD flags = 0;
  dialog->GetOptions(&flags);
  flags |= FOS_FORCEFILESYSTEM;
  if (options.directory) flags |= FOS_PICKFOLDERS;
  if (options.multiple) flags |= FOS_ALLOWMULTISELECT;
  dialog->SetOptions(flags);

  apply_dialog_defaults(dialog, options);
  std::vector<std::wstring> names;
  std::vector<std::wstring> patterns;
  apply_dialog_filters(dialog, options, names, patterns);

  hr = dialog->Show(nullptr);
  if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
    dialog->Release();
    return FileDialogResult{};
  }
  if (FAILED(hr)) {
    dialog->Release();
    return unexpected(Error::runtime("the native open dialog failed"));
  }

  FileDialogResult result;
  IShellItemArray* items = nullptr;
  if (SUCCEEDED(dialog->GetResults(&items)) && items != nullptr) {
    DWORD count = 0;
    items->GetCount(&count);
    for (DWORD index = 0; index < count; ++index) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(items->GetItemAt(index, &item)) && item != nullptr) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr) {
          result.paths.push_back(wide_to_utf8(path));
          CoTaskMemFree(path);
        }
        item->Release();
      }
    }
    items->Release();
  }
  dialog->Release();
  return result;
}

Result<std::string> dialog_save(const FileDialogOptions& options) {
  IFileSaveDialog* dialog = nullptr;
  HRESULT hr =
      CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
  if (FAILED(hr) || dialog == nullptr) {
    return unexpected(Error::runtime("failed to create the native save dialog"));
  }

  DWORD flags = 0;
  dialog->GetOptions(&flags);
  flags |= FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT;
  dialog->SetOptions(flags);

  apply_dialog_defaults(dialog, options);
  std::vector<std::wstring> names;
  std::vector<std::wstring> patterns;
  apply_dialog_filters(dialog, options, names, patterns);

  hr = dialog->Show(nullptr);
  if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
    dialog->Release();
    return std::string();
  }
  if (FAILED(hr)) {
    dialog->Release();
    return unexpected(Error::runtime("the native save dialog failed"));
  }

  std::string result;
  IShellItem* item = nullptr;
  if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr) {
    PWSTR path = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr) {
      result = wide_to_utf8(path);
      CoTaskMemFree(path);
    }
    item->Release();
  }
  dialog->Release();
  return result;
}

Result<void> dialog_message(const std::string& title, const std::string& message,
                            const std::string& kind) {
  UINT type = MB_OK | MB_SETFOREGROUND;
  if (kind == "warning") {
    type |= MB_ICONWARNING;
  } else if (kind == "error") {
    type |= MB_ICONERROR;
  } else {
    type |= MB_ICONINFORMATION;
  }
  MessageBoxW(nullptr, utf8_to_wide(message).c_str(), utf8_to_wide(title).c_str(), type);
  return {};
}

Result<std::string> clipboard_read_text() {
  if (!OpenClipboard(nullptr)) {
    return unexpected(Error::runtime("cannot open the clipboard"));
  }
  std::string result;
  if (HANDLE handle = GetClipboardData(CF_UNICODETEXT); handle != nullptr) {
    if (auto* text = static_cast<const wchar_t*>(GlobalLock(handle)); text != nullptr) {
      result = wide_to_utf8(text);
      GlobalUnlock(handle);
    }
  }
  CloseClipboard();
  return result;
}

Result<void> clipboard_write_text(const std::string& text) {
  if (!OpenClipboard(nullptr)) {
    return unexpected(Error::runtime("cannot open the clipboard"));
  }
  EmptyClipboard();
  const std::wstring wide = utf8_to_wide(text);
  const SIZE_T bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL handle = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (handle == nullptr) {
    CloseClipboard();
    return unexpected(Error::runtime("cannot allocate clipboard memory"));
  }
  if (auto* buffer = static_cast<wchar_t*>(GlobalLock(handle)); buffer != nullptr) {
    std::memcpy(buffer, wide.c_str(), bytes);
    GlobalUnlock(handle);
  }
  if (SetClipboardData(CF_UNICODETEXT, handle) == nullptr) {
    GlobalFree(handle);
    CloseClipboard();
    return unexpected(Error::runtime("cannot set the clipboard data"));
  }
  CloseClipboard();
  return {};
}

bool clipboard_has_text() { return IsClipboardFormatAvailable(CF_UNICODETEXT) != FALSE; }

Result<void> shell_open(const std::string& target) {
  const HINSTANCE result = ShellExecuteW(nullptr, L"open", utf8_to_wide(target).c_str(), nullptr,
                                         nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(result) <= 32) {
    return unexpected(Error::io("failed to open `" + target + "`"));
  }
  return {};
}

// ---------------------------------------------------------------------------
// HTTP (WinHTTP) and update package launch
// ---------------------------------------------------------------------------

namespace {

struct WinHttpHandles {
  HINTERNET session = nullptr;
  HINTERNET connection = nullptr;
  HINTERNET request = nullptr;

  ~WinHttpHandles() {
    if (request != nullptr) WinHttpCloseHandle(request);
    if (connection != nullptr) WinHttpCloseHandle(connection);
    if (session != nullptr) WinHttpCloseHandle(session);
  }
};

Result<WinHttpHandles> open_winhttp_request(const std::string& url,
                                            const std::vector<std::string>& headers,
                                            DWORD* status_out) {
  const std::wstring wide_url = utf8_to_wide(url);
  URL_COMPONENTS components{};
  components.dwStructSize = sizeof(components);
  components.dwSchemeLength = static_cast<DWORD>(-1);
  components.dwHostNameLength = static_cast<DWORD>(-1);
  components.dwUrlPathLength = static_cast<DWORD>(-1);
  components.dwExtraInfoLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wide_url.c_str(), 0, 0, &components)) {
    return unexpected(Error::io("invalid URL `" + url + "`"));
  }
  const std::wstring host(components.lpszHostName, components.dwHostNameLength);
  std::wstring path(components.lpszUrlPath, components.dwUrlPathLength);
  if (components.dwExtraInfoLength > 0) {
    path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
  }

  WinHttpHandles handles;
  handles.session = WinHttpOpen(L"tauri-cpp/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (handles.session == nullptr) {
    return unexpected(Error::io("WinHttpOpen failed"));
  }
  handles.connection = WinHttpConnect(handles.session, host.c_str(), components.nPort, 0);
  if (handles.connection == nullptr) {
    return unexpected(Error::io("WinHttpConnect failed"));
  }
  handles.request =
      WinHttpOpenRequest(handles.connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                         WINHTTP_DEFAULT_ACCEPT_TYPES,
                         components.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
  if (handles.request == nullptr) {
    return unexpected(Error::io("WinHttpOpenRequest failed"));
  }
  for (const auto& header : headers) {
    const std::wstring wide = utf8_to_wide(header) + L"\r\n";
    WinHttpAddRequestHeaders(handles.request, wide.c_str(), static_cast<DWORD>(wide.size()),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
  }
  if (!WinHttpSendRequest(handles.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                          WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(handles.request, nullptr)) {
    return unexpected(Error::io("HTTP request failed for `" + url + "`"));
  }
  DWORD status = 0;
  DWORD size = sizeof(status);
  WinHttpQueryHeaders(handles.request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                      WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
  if (status_out != nullptr) *status_out = status;
  return handles;
}

}  // namespace

Result<HttpResponse> platform_http_get(const std::string& url,
                                       const std::vector<std::string>& headers) {
  DWORD status = 0;
  auto handles = open_winhttp_request(url, headers, &status);
  if (!handles) return unexpected(handles.error());

  HttpResponse response;
  response.status = static_cast<long>(status);
  std::vector<char> buffer(64 * 1024);
  for (;;) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(handles->request, &available)) break;
    if (available == 0) break;
    while (available > 0) {
      const DWORD chunk = available > buffer.size() ? static_cast<DWORD>(buffer.size()) : available;
      DWORD read = 0;
      if (!WinHttpReadData(handles->request, buffer.data(), chunk, &read) || read == 0) break;
      response.body.append(buffer.data(), read);
      available -= read;
    }
  }
  return response;
}

Result<void> platform_http_download(const std::string& url,
                                    const std::filesystem::path& destination) {
  DWORD status = 0;
  auto handles = open_winhttp_request(url, {}, &status);
  if (!handles) return unexpected(handles.error());
  if (status < 200 || status >= 300) {
    return unexpected(Error::io("HTTP " + std::to_string(status) + " for `" + url + "`"));
  }
  std::ofstream output(destination, std::ios::binary | std::ios::trunc);
  if (!output) {
    return unexpected(Error::io("cannot write `" + destination.string() + "`"));
  }
  std::vector<char> buffer(64 * 1024);
  for (;;) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(handles->request, &available)) break;
    if (available == 0) break;
    while (available > 0) {
      const DWORD chunk = available > buffer.size() ? static_cast<DWORD>(buffer.size()) : available;
      DWORD read = 0;
      if (!WinHttpReadData(handles->request, buffer.data(), chunk, &read) || read == 0) break;
      output.write(buffer.data(), read);
      available -= read;
    }
  }
  if (!output) return unexpected(Error::io("failed to write the downloaded update"));
  return {};
}

Result<void> install_update_package(const std::filesystem::path& package) {
  const std::wstring wide = package.wstring();
  std::wstring extension = package.extension().wstring();
  for (wchar_t& character : extension) {
    character = static_cast<wchar_t>(std::towlower(character));
  }

  // NSIS installers understand `/S`, MSI packages run silently through
  // msiexec. Both still trigger the usual elevation prompt when needed.
  HINSTANCE result = nullptr;
  if (extension == L".msi") {
    const std::wstring parameters = L"/i \"" + wide + L"\" /qn /norestart";
    result = ShellExecuteW(nullptr, L"runas", L"msiexec.exe", parameters.c_str(), nullptr, SW_HIDE);
  } else if (extension == L".exe") {
    result = ShellExecuteW(nullptr, L"open", wide.c_str(), L"/S", nullptr, SW_SHOWNORMAL);
  } else {
    result = ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }
  if (reinterpret_cast<INT_PTR>(result) <= 32) {
    return unexpected(Error::io("failed to launch the update package"));
  }
  return {};
}
}  // namespace tauri::detail
