// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Win32 application menu bar, tray icons and global shortcuts.

#include "ui.hpp"

#include <shellapi.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "runtime.hpp"
#include "tauri/log.hpp"
#include "utf.hpp"

namespace tauri::detail {
namespace {

struct MenuCommandMap {
  std::unordered_map<UINT, std::string> ids;
  UINT next = 1000;
};

struct AppMenuState {
  std::mutex mutex;
  HMENU handle = nullptr;
  MenuCommandMap commands;
  MenuClickCallback callback;
  bool installed = false;
  bool visible = true;
};

AppMenuState& app_menu() {
  static AppMenuState state;
  return state;
}

std::vector<HWND>& tracked_windows() {
  static std::vector<HWND> windows;
  return windows;
}

HMENU build_menu(const std::vector<MenuItem>& items, MenuCommandMap& map);

void append_menu_item(HMENU menu, const MenuItem& item, MenuCommandMap& map) {
  if (item.kind == MenuItem::Kind::Separator) {
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    return;
  }
  std::wstring text = utf8_to_wide(item.text);
  if (item.kind == MenuItem::Kind::Submenu) {
    HMENU submenu = build_menu(item.children, map);
    AppendMenuW(menu, MF_POPUP | MF_STRING, reinterpret_cast<UINT_PTR>(submenu), text.c_str());
    return;
  }
  const UINT command = map.next++;
  map.ids[command] = item.id;
  if (!item.accelerator.key.empty()) {
    text += L"\t";
    text += utf8_to_wide(accelerator_text(item.accelerator));
  }
  UINT flags = MF_STRING;
  if (!item.enabled) flags |= MF_GRAYED;
  if (item.kind == MenuItem::Kind::Check && item.checked) flags |= MF_CHECKED;
  AppendMenuW(menu, flags, command, text.c_str());
}

HMENU build_menu(const std::vector<MenuItem>& items, MenuCommandMap& map) {
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr) return nullptr;
  for (const auto& item : items) append_menu_item(menu, item, map);
  return menu;
}

void apply_menu_locked(HWND window, HMENU menu) {
  SetMenu(window, menu);
  DrawMenuBar(window);
}

// ---- Tray icons -----------------------------------------------------------

constexpr UINT kTrayCallbackMessage = WM_APP + 0x51;

struct TrayState {
  UINT uid = 0;
  NOTIFYICONDATAW data{};
  HMENU menu = nullptr;
  MenuCommandMap commands;
  TrayMenuClickCallback menu_callback;
  TrayClickCallback click_callback;
  bool visible = true;
};

std::unordered_map<std::string, std::unique_ptr<TrayState>>& tray_map() {
  static std::unordered_map<std::string, std::unique_ptr<TrayState>> trays;
  return trays;
}

std::mutex& tray_mutex() {
  static std::mutex mutex;
  return mutex;
}

UINT next_tray_uid() {
  static UINT uid = 0;
  return ++uid;
}

LRESULT CALLBACK tray_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message != kTrayCallbackMessage) {
    return DefWindowProcW(window, message, wparam, lparam);
  }
  const UINT uid = static_cast<UINT>(wparam);
  const UINT mouse = LOWORD(lparam);
  std::lock_guard<std::mutex> lock(tray_mutex());
  for (auto& [id, tray] : tray_map()) {
    (void)id;
    if (tray->uid != uid) continue;
    if (mouse == WM_RBUTTONUP || mouse == WM_CONTEXTMENU) {
      POINT point{};
      GetCursorPos(&point);
      if (tray->menu != nullptr) {
        SetForegroundWindow(window);
        const UINT command =
            TrackPopupMenu(tray->menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, point.x,
                           point.y, 0, window, nullptr);
        PostMessageW(window, WM_NULL, 0, 0);
        if (command != 0 && tray->menu_callback) {
          auto it = tray->commands.ids.find(command);
          if (it != tray->commands.ids.end()) {
            const TrayMenuClickCallback callback = tray->menu_callback;
            const std::string selected = it->second;
            callback(selected);
          }
        }
      }
      if (tray->click_callback) tray->click_callback(2, point.x, point.y);
    } else if (mouse == WM_LBUTTONDBLCLK) {
      if (tray->click_callback) tray->click_callback(1, 0.0, 0.0);
    } else if (mouse == WM_LBUTTONUP) {
      if (tray->click_callback) tray->click_callback(0, 0.0, 0.0);
    }
    break;
  }
  return 0;
}

HWND tray_window() {
  static HWND window = nullptr;
  if (window != nullptr) return window;
  static std::once_flag once;
  std::call_once(once, [] {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &tray_window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"TauriCppTrayWindow";
    RegisterClassExW(&window_class);
  });
  window = CreateWindowExW(0, L"TauriCppTrayWindow", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  return window;
}

void copy_tooltip(NOTIFYICONDATAW& data, const std::string& tooltip) {
  const std::wstring wide = utf8_to_wide(tooltip);
  wcsncpy_s(data.szTip, ARRAYSIZE(data.szTip), wide.c_str(), _TRUNCATE);
}

HICON load_tray_icon(const std::string& path) {
  if (!path.empty()) {
    HICON icon = static_cast<HICON>(LoadImageW(nullptr, utf8_to_wide(path).c_str(), IMAGE_ICON, 0,
                                               0, LR_LOADFROMFILE | LR_DEFAULTSIZE));
    if (icon != nullptr) return icon;
    logger()->warn("failed to load tray icon `{}`", path);
  }
  return LoadIconW(nullptr, IDI_APPLICATION);
}

// ---- Global shortcuts -----------------------------------------------------

struct ShortcutState {
  UINT id = 0;
  std::function<void()> handler;
};

std::unordered_map<std::string, ShortcutState>& shortcut_map() {
  static std::unordered_map<std::string, ShortcutState> shortcuts;
  return shortcuts;
}

std::mutex& shortcut_mutex() {
  static std::mutex mutex;
  return mutex;
}

UINT next_hotkey_id() {
  static UINT id = 0;
  return ++id;
}

LRESULT CALLBACK hotkey_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message != WM_HOTKEY) return DefWindowProcW(window, message, wparam, lparam);
  const UINT id = static_cast<UINT>(wparam);
  (void)lparam;
  std::function<void()> handler;
  {
    std::lock_guard<std::mutex> lock(shortcut_mutex());
    for (const auto& [accelerator, state] : shortcut_map()) {
      (void)accelerator;
      if (state.id == id) {
        handler = state.handler;
        break;
      }
    }
  }
  if (handler) {
    try {
      handler();
    } catch (const std::exception& error) {
      logger()->error("global shortcut handler failed: {}", error.what());
    }
  }
  return 0;
}

HWND hotkey_window() {
  static HWND window = nullptr;
  if (window != nullptr) return window;
  static std::once_flag once;
  std::call_once(once, [] {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &hotkey_window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"TauriCppHotkeyWindow";
    RegisterClassExW(&window_class);
  });
  window = CreateWindowExW(0, L"TauriCppHotkeyWindow", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  return window;
}

Result<UINT> virtual_key_for(const Accelerator& accelerator) {
  const std::string& key = accelerator.key;
  if (key.size() == 1) {
    const char character = key.front();
    if (character >= 'A' && character <= 'Z') return static_cast<UINT>(character);
    if (character >= '0' && character <= '9') return static_cast<UINT>(character);
  }
  if (key.size() >= 2 && key.front() == 'F') {
    const int number = std::atoi(key.c_str() + 1);
    if (number >= 1 && number <= 24) return VK_F1 + static_cast<UINT>(number - 1);
  }
  static const std::unordered_map<std::string, UINT> kNamedKeys = {
      {"Enter", VK_RETURN},      {"Escape", VK_ESCAPE},
      {"Space", VK_SPACE},       {"Tab", VK_TAB},
      {"Backspace", VK_BACK},    {"Delete", VK_DELETE},
      {"Insert", VK_INSERT},     {"Left", VK_LEFT},
      {"Right", VK_RIGHT},       {"Up", VK_UP},
      {"Down", VK_DOWN},         {"Home", VK_HOME},
      {"End", VK_END},           {"PageUp", VK_PRIOR},
      {"PageDown", VK_NEXT},     {"Comma", VK_OEM_COMMA},
      {"Period", VK_OEM_PERIOD}, {"Slash", VK_OEM_2},
      {"Semicolon", VK_OEM_1},   {"Quote", VK_OEM_7},
      {"BracketLeft", VK_OEM_4}, {"BracketRight", VK_OEM_6},
      {"Minus", VK_OEM_MINUS},   {"Equal", VK_OEM_PLUS},
      {"Backquote", VK_OEM_3},   {"Backslash", VK_OEM_5},
  };
  auto it = kNamedKeys.find(key);
  if (it == kNamedKeys.end()) {
    return unexpected(Error::unsupported("unsupported accelerator key `" + key + "`"));
  }
  return it->second;
}

}  // namespace

// ---------------------------------------------------------------------------
// Window tracking
// ---------------------------------------------------------------------------

void register_window_for_ui(HWND window) {
  auto& windows = tracked_windows();
  if (std::find(windows.begin(), windows.end(), window) == windows.end()) {
    windows.push_back(window);
  }
}

void unregister_window_for_ui(HWND window) {
  auto& windows = tracked_windows();
  windows.erase(std::remove(windows.begin(), windows.end(), window), windows.end());
}

void apply_menu_to_window(HWND window) {
  AppMenuState& state = app_menu();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (!state.installed || state.handle == nullptr) return;
  apply_menu_locked(window, state.visible ? state.handle : nullptr);
}

bool dispatch_menu_command(unsigned command_id) {
  MenuClickCallback callback;
  std::string id;
  {
    AppMenuState& state = app_menu();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.installed) return false;
    auto it = state.commands.ids.find(command_id);
    if (it == state.commands.ids.end()) return false;
    callback = state.callback;
    id = it->second;
  }
  if (callback) callback(id);
  return true;
}

// ---------------------------------------------------------------------------
// Menu bar
// ---------------------------------------------------------------------------

Result<void> set_app_menu(const Menu& menu, MenuClickCallback callback) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("the menu must be installed on the main thread"));
  }
  AppMenuState& state = app_menu();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (HWND window : tracked_windows()) apply_menu_locked(window, nullptr);
  if (state.handle != nullptr) {
    DestroyMenu(state.handle);
    state.handle = nullptr;
  }
  state.commands = MenuCommandMap{};
  state.callback = std::move(callback);
  state.handle = build_menu(menu.items(), state.commands);
  state.installed = state.handle != nullptr;
  for (HWND window : tracked_windows()) {
    apply_menu_locked(window, state.visible ? state.handle : nullptr);
  }
  return {};
}

Result<void> remove_app_menu() {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("the menu must be removed on the main thread"));
  }
  AppMenuState& state = app_menu();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (HWND window : tracked_windows()) apply_menu_locked(window, nullptr);
  if (state.handle != nullptr) DestroyMenu(state.handle);
  state.handle = nullptr;
  state.commands = MenuCommandMap{};
  state.installed = false;
  state.callback = nullptr;
  return {};
}

Result<void> set_app_menu_visible(bool visible) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("the menu must be toggled on the main thread"));
  }
  AppMenuState& state = app_menu();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.visible = visible;
  if (!state.installed || state.handle == nullptr) return {};
  for (HWND window : tracked_windows()) {
    apply_menu_locked(window, visible ? state.handle : nullptr);
  }
  return {};
}

// ---------------------------------------------------------------------------
// Tray icons
// ---------------------------------------------------------------------------

Result<void> create_tray(const TrayCreateOptions& options, TrayMenuClickCallback menu_callback,
                         TrayClickCallback click_callback) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("tray icons must be created on the main thread"));
  }
  std::lock_guard<std::mutex> lock(tray_mutex());
  auto& trays = tray_map();
  if (trays.find(options.id) != trays.end()) {
    return unexpected(
        Error::invalid_args("a tray icon with id `" + options.id + "` already exists"));
  }

  auto state = std::make_unique<TrayState>();
  state->uid = next_tray_uid();
  state->menu = build_menu(options.menu.items(), state->commands);
  state->menu_callback = std::move(menu_callback);
  state->click_callback = std::move(click_callback);

  NOTIFYICONDATAW& data = state->data;
  data.cbSize = sizeof(data);
  data.hWnd = tray_window();
  data.uID = state->uid;
  data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  data.uCallbackMessage = kTrayCallbackMessage;
  data.hIcon = load_tray_icon(options.icon);
  copy_tooltip(data, options.tooltip);

  if (!Shell_NotifyIconW(NIM_ADD, &data)) {
    if (state->menu != nullptr) DestroyMenu(state->menu);
    return unexpected(Error::runtime("failed to add the tray icon"));
  }
  if (!options.tooltip.empty()) {
    data.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &data);
  }
  trays.emplace(options.id, std::move(state));
  return {};
}

Result<void> remove_tray(const std::string& id) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("tray icons must be removed on the main thread"));
  }
  std::lock_guard<std::mutex> lock(tray_mutex());
  auto& trays = tray_map();
  auto it = trays.find(id);
  if (it == trays.end()) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  Shell_NotifyIconW(NIM_DELETE, &it->second->data);
  if (it->second->menu != nullptr) DestroyMenu(it->second->menu);
  trays.erase(it);
  return {};
}

Result<void> set_tray_menu(const std::string& id, const Menu& menu,
                           TrayMenuClickCallback menu_callback) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("tray icons must be updated on the main thread"));
  }
  std::lock_guard<std::mutex> lock(tray_mutex());
  auto& trays = tray_map();
  auto it = trays.find(id);
  if (it == trays.end()) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  if (it->second->menu != nullptr) DestroyMenu(it->second->menu);
  it->second->commands = MenuCommandMap{};
  it->second->menu = build_menu(menu.items(), it->second->commands);
  it->second->menu_callback = std::move(menu_callback);
  return {};
}

Result<void> set_tray_tooltip(const std::string& id, const std::string& tooltip) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  auto& trays = tray_map();
  auto it = trays.find(id);
  if (it == trays.end()) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  copy_tooltip(it->second->data, tooltip);
  it->second->data.uFlags = NIF_TIP;
  Shell_NotifyIconW(NIM_MODIFY, &it->second->data);
  return {};
}

Result<void> set_tray_visible(const std::string& id, bool visible) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  auto& trays = tray_map();
  auto it = trays.find(id);
  if (it == trays.end()) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  if (it->second->visible == visible) return {};
  it->second->visible = visible;
  if (visible) {
    it->second->data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    Shell_NotifyIconW(NIM_ADD, &it->second->data);
  } else {
    Shell_NotifyIconW(NIM_DELETE, &it->second->data);
  }
  return {};
}

Result<void> set_tray_icon(const std::string& id, const std::string& icon) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  auto& trays = tray_map();
  auto it = trays.find(id);
  if (it == trays.end()) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  it->second->data.hIcon = load_tray_icon(icon);
  it->second->data.uFlags = NIF_ICON;
  Shell_NotifyIconW(NIM_MODIFY, &it->second->data);
  return {};
}

bool tray_is_visible(const std::string& id) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  auto& trays = tray_map();
  auto it = trays.find(id);
  return it != trays.end() && it->second->visible;
}

// ---------------------------------------------------------------------------
// Global shortcuts
// ---------------------------------------------------------------------------

Result<void> register_global_shortcut(const std::string& accelerator,
                                      std::function<void()> handler) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("global shortcuts must be registered on the main thread"));
  }
  std::lock_guard<std::mutex> lock(shortcut_mutex());
  auto& shortcuts = shortcut_map();
  if (shortcuts.find(accelerator) != shortcuts.end()) {
    return unexpected(Error::invalid_args("shortcut `" + accelerator + "` is already registered"));
  }
  auto parsed = parse_accelerator(accelerator);
  if (!parsed) return unexpected(parsed.error());
  auto virtual_key = virtual_key_for(*parsed);
  if (!virtual_key) return unexpected(virtual_key.error());

  UINT modifiers = 0;
  if (parsed->control || parsed->command_or_control) modifiers |= MOD_CONTROL;
  if (parsed->shift) modifiers |= MOD_SHIFT;
  if (parsed->alt) modifiers |= MOD_ALT;
  if (parsed->meta) modifiers |= MOD_WIN;

  ShortcutState state;
  state.id = next_hotkey_id();
  state.handler = std::move(handler);
  if (!RegisterHotKey(hotkey_window(), state.id, modifiers, *virtual_key)) {
    return unexpected(Error::runtime("failed to register global shortcut `" + accelerator + "`"));
  }
  shortcuts.emplace(accelerator, std::move(state));
  return {};
}

Result<void> unregister_global_shortcut(const std::string& accelerator) {
  std::lock_guard<std::mutex> lock(shortcut_mutex());
  auto& shortcuts = shortcut_map();
  auto it = shortcuts.find(accelerator);
  if (it == shortcuts.end()) {
    return unexpected(Error::not_found("shortcut `" + accelerator + "` is not registered"));
  }
  UnregisterHotKey(hotkey_window(), it->second.id);
  shortcuts.erase(it);
  return {};
}

void unregister_all_global_shortcuts() {
  std::lock_guard<std::mutex> lock(shortcut_mutex());
  auto& shortcuts = shortcut_map();
  for (const auto& [accelerator, state] : shortcuts) {
    (void)accelerator;
    UnregisterHotKey(hotkey_window(), state.id);
  }
  shortcuts.clear();
}

}  // namespace tauri::detail
