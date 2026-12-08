// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// GTK application menu bar, tray icons and global shortcuts.

#include "ui.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <gio/gio.h>
#include "runtime_common.hpp"

#include "tauri/log.hpp"

#if defined(TAURI_HAS_APPINDICATOR)
#include <libayatana-appindicator/app-indicator.h>
#endif

#if defined(TAURI_HAS_X11)
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <gdk/gdkx.h>
#endif

#if defined(GDK_WINDOWING_WAYLAND)
#include <gdk/gdkwayland.h>
#endif

namespace tauri::detail {
namespace {

struct LinuxMenuState {
  std::mutex mutex;
  Menu menu;
  MenuClickCallback callback;
  bool installed = false;
  bool visible = true;
};

struct WindowUiEntry {
  GtkWidget* window = nullptr;
  GtkWidget* box = nullptr;
  GtkWidget* menubar = nullptr;
  bool has_window_menu = false;
  Menu window_menu;
  MenuClickCallback window_callback;
};

LinuxMenuState& menu_state() {
  static LinuxMenuState state;
  return state;
}

std::unordered_map<GtkWidget*, WindowUiEntry>& window_entries() {
  static std::unordered_map<GtkWidget*, WindowUiEntry> entries;
  return entries;
}

std::mutex& window_entries_mutex() {
  static std::mutex mutex;
  return mutex;
}

void dispatch_menu_id(const std::string& id) {
  MenuClickCallback callback;
  {
    LinuxMenuState& state = menu_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    callback = state.callback;
  }
  if (callback) callback(id);
}

MenuClickCallback window_callback_for(GtkWidget* item) {
  MenuClickCallback callback;
  {
    std::lock_guard<std::mutex> window_lock(window_entries_mutex());
    for (const auto& [window, entry] : window_entries()) {
      (void)window;
      if (!entry.has_window_menu) continue;
      if (entry.menubar == nullptr) continue;
      if (gtk_widget_is_ancestor(item, entry.menubar)) {
        callback = entry.window_callback;
        break;
      }
    }
  }
  return callback;
}

void on_menu_item_activated(GtkMenuItem* item, gpointer data) {
  auto* id = static_cast<char*>(data);
  if (id == nullptr) return;
  MenuClickCallback window_callback = window_callback_for(GTK_WIDGET(item));
  if (window_callback) {
    window_callback(id);
  } else {
    dispatch_menu_id(id);
  }
}

void append_menu_item(GtkWidget* shell, const MenuItem& item);

GtkWidget* build_menu_bar(const std::vector<MenuItem>& items) {
  GtkWidget* bar = gtk_menu_bar_new();
  for (const auto& item : items) append_menu_item(bar, item);
  return bar;
}

void append_menu_item(GtkWidget* shell, const MenuItem& item) {
  if (item.kind == MenuItem::Kind::Separator) {
    gtk_menu_shell_append(GTK_MENU_SHELL(shell), gtk_separator_menu_item_new());
    return;
  }
  if (item.kind == MenuItem::Kind::Submenu) {
    GtkWidget* entry = gtk_menu_item_new_with_label(item.text.c_str());
    GtkWidget* submenu = gtk_menu_new();
    for (const auto& child : item.children) append_menu_item(submenu, child);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(entry), submenu);
    gtk_menu_shell_append(GTK_MENU_SHELL(shell), entry);
    return;
  }
  std::string label = item.text;
  if (!item.accelerator.key.empty()) {
    label += "  ";
    label += accelerator_text(item.accelerator);
  }
  GtkWidget* entry = gtk_menu_item_new_with_label(label.c_str());
  gtk_widget_set_sensitive(entry, item.enabled ? TRUE : FALSE);
  if (item.kind == MenuItem::Kind::Check && item.checked) {
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(entry), TRUE);
  }
  g_signal_connect_data(
      entry, "activate", G_CALLBACK(on_menu_item_activated), g_strdup(item.id.c_str()),
      [](gpointer data, GClosure*) { g_free(data); }, G_CONNECT_AFTER);
  gtk_menu_shell_append(GTK_MENU_SHELL(shell), entry);
}

void rebuild_window_menu_locked(WindowUiEntry& entry) {
  LinuxMenuState& state = menu_state();
  if (entry.menubar != nullptr) {
    gtk_widget_destroy(entry.menubar);
    entry.menubar = nullptr;
  }
  const bool have_menu = entry.has_window_menu || (state.installed && state.visible);
  if (!have_menu) return;
  GtkWidget* bar =
      build_menu_bar(entry.has_window_menu ? entry.window_menu.items() : state.menu.items());
  gtk_box_pack_start(GTK_BOX(entry.box), bar, FALSE, FALSE, 0);
  gtk_box_reorder_child(GTK_BOX(entry.box), bar, 0);
  gtk_widget_show_all(bar);
  entry.menubar = bar;
}

// ---- Tray icons -----------------------------------------------------------

struct TrayState {
  GtkStatusIcon* icon = nullptr;
  GtkWidget* menu = nullptr;
  TrayMenuClickCallback menu_callback;
  TrayClickCallback click_callback;
  bool visible = true;
  std::vector<GtkWidget*> retired_menus;
#if defined(TAURI_HAS_APPINDICATOR)
  AppIndicator* indicator = nullptr;
#endif
};

#if defined(TAURI_HAS_APPINDICATOR)
bool tray_uses_indicator(const TrayState* state) { return state->indicator != nullptr; }
#else
bool tray_uses_indicator(const TrayState*) { return false; }
#endif

std::unordered_map<std::string, std::unique_ptr<TrayState>>& tray_map() {
  static std::unordered_map<std::string, std::unique_ptr<TrayState>> trays;
  return trays;
}

std::mutex& tray_mutex() {
  static std::mutex mutex;
  return mutex;
}

void on_tray_menu_item_activated(GtkMenuItem* item, gpointer data) {
  (void)item;
  auto* payload = static_cast<std::pair<TrayState*, std::string>*>(data);
  if (payload == nullptr) return;
  TrayMenuClickCallback callback = payload->first->menu_callback;
  if (callback) callback(payload->second);
}

void on_tray_popup_menu(GtkStatusIcon* icon, guint button, guint activate_time, gpointer data) {
  auto* state = static_cast<TrayState*>(data);
  if (state == nullptr || state->menu == nullptr) return;
  gtk_menu_popup_at_pointer(GTK_MENU(state->menu), nullptr);
  (void)icon;
  (void)button;
  (void)activate_time;
}

void on_tray_activated(GtkStatusIcon* icon, gpointer data) {
  (void)icon;
  auto* state = static_cast<TrayState*>(data);
  if (state == nullptr) return;
  if (state->click_callback) state->click_callback(0, 0.0, 0.0);
}

void build_tray_menu(TrayState* state, const Menu& menu) {
  if (state->menu != nullptr) {
    gtk_widget_destroy(state->menu);
    state->menu = nullptr;
  }
  GtkWidget* gtk_menu = gtk_menu_new();
  for (const auto& item : menu.items()) {
    if (item.kind == MenuItem::Kind::Separator) {
      gtk_menu_shell_append(GTK_MENU_SHELL(gtk_menu), gtk_separator_menu_item_new());
      continue;
    }
    if (item.kind == MenuItem::Kind::Submenu) {
      GtkWidget* parent = gtk_menu_item_new_with_label(item.text.c_str());
      GtkWidget* submenu = gtk_menu_new();
      for (const auto& child : item.children) {
        if (child.kind != MenuItem::Kind::Normal && child.kind != MenuItem::Kind::Check) continue;
        GtkWidget* entry = gtk_menu_item_new_with_label(child.text.c_str());
        auto* payload = new std::pair<TrayState*, std::string>(state, child.id);
        g_signal_connect_data(
            entry, "activate", G_CALLBACK(on_tray_menu_item_activated), payload,
            [](gpointer data, GClosure*) {
              delete static_cast<std::pair<TrayState*, std::string>*>(data);
            },
            G_CONNECT_AFTER);
        gtk_menu_shell_append(GTK_MENU_SHELL(submenu), entry);
      }
      gtk_menu_item_set_submenu(GTK_MENU_ITEM(parent), submenu);
      gtk_menu_shell_append(GTK_MENU_SHELL(gtk_menu), parent);
      continue;
    }
    GtkWidget* entry = gtk_menu_item_new_with_label(item.text.c_str());
    auto* payload = new std::pair<TrayState*, std::string>(state, item.id);
    g_signal_connect_data(
        entry, "activate", G_CALLBACK(on_tray_menu_item_activated), payload,
        [](gpointer data, GClosure*) {
          delete static_cast<std::pair<TrayState*, std::string>*>(data);
        },
        G_CONNECT_AFTER);
    gtk_menu_shell_append(GTK_MENU_SHELL(gtk_menu), entry);
  }
  gtk_widget_show_all(gtk_menu);
  state->menu = gtk_menu;
}

TrayState* find_tray_locked(const std::string& id) {
  auto it = tray_map().find(id);
  return it == tray_map().end() ? nullptr : it->second.get();
}

}  // namespace

// ---------------------------------------------------------------------------
// Window tracking and menu bar
// ---------------------------------------------------------------------------

void register_window_for_ui(GtkWidget* window, GtkWidget* box) {
  std::lock_guard<std::mutex> lock(window_entries_mutex());
  WindowUiEntry entry;
  entry.window = window;
  entry.box = box;
  auto& entries = window_entries();
  auto existing = entries.find(window);
  if (existing != entries.end()) {
    existing->second.box = box;
    entry.menubar = existing->second.menubar;
  }
  entries[window] = entry;
}

void unregister_window_for_ui(GtkWidget* window) {
  std::lock_guard<std::mutex> lock(window_entries_mutex());
  window_entries().erase(window);
}

void apply_menu_to_window(GtkWidget* window, GtkWidget* box) {
  std::lock_guard<std::mutex> window_lock(window_entries_mutex());
  auto& entries = window_entries();
  WindowUiEntry& entry = entries[window];
  entry.window = window;
  entry.box = box;
  LinuxMenuState& state = menu_state();
  std::lock_guard<std::mutex> menu_lock(state.mutex);
  rebuild_window_menu_locked(entry);
}

Result<void> set_app_menu(const Menu& menu, MenuClickCallback callback) {
  {
    LinuxMenuState& state = menu_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.menu = menu;
    state.callback = std::move(callback);
    state.installed = !menu.empty();
  }
  std::lock_guard<std::mutex> window_lock(window_entries_mutex());
  LinuxMenuState& state = menu_state();
  std::lock_guard<std::mutex> menu_lock(state.mutex);
  for (auto& [window, entry] : window_entries()) {
    (void)window;
    rebuild_window_menu_locked(entry);
  }
  return {};
}

Result<void> remove_app_menu() {
  {
    LinuxMenuState& state = menu_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.installed = false;
    state.menu = Menu();
    state.callback = nullptr;
  }
  std::lock_guard<std::mutex> window_lock(window_entries_mutex());
  LinuxMenuState& state = menu_state();
  std::lock_guard<std::mutex> menu_lock(state.mutex);
  for (auto& [window, entry] : window_entries()) {
    (void)window;
    rebuild_window_menu_locked(entry);
  }
  return {};
}

Result<void> set_app_menu_visible(bool visible) {
  {
    LinuxMenuState& state = menu_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.visible = visible;
  }
  std::lock_guard<std::mutex> window_lock(window_entries_mutex());
  LinuxMenuState& state = menu_state();
  std::lock_guard<std::mutex> menu_lock(state.mutex);
  for (auto& [window, entry] : window_entries()) {
    (void)window;
    rebuild_window_menu_locked(entry);
  }
  return {};
}

// ---------------------------------------------------------------------------
// Tray icons
// ---------------------------------------------------------------------------

Result<void> create_tray(const TrayCreateOptions& options, TrayMenuClickCallback menu_callback,
                         TrayClickCallback click_callback) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  if (tray_map().find(options.id) != tray_map().end()) {
    return unexpected(
        Error::invalid_args("a tray icon with id `" + options.id + "` already exists"));
  }
  auto state = std::make_unique<TrayState>();
  state->menu_callback = std::move(menu_callback);
  state->click_callback = std::move(click_callback);
  build_tray_menu(state.get(), options.menu);

#if defined(TAURI_HAS_APPINDICATOR)
  const char* icon_name = options.icon.empty() ? "application-x-executable" : options.icon.c_str();
  AppIndicator* indicator =
      app_indicator_new(options.id.c_str(), icon_name, APP_INDICATOR_CATEGORY_APPLICATION_STATUS);
  if (indicator != nullptr) {
    state->indicator = indicator;
    app_indicator_set_status(indicator, APP_INDICATOR_STATUS_ACTIVE);
    if (!options.tooltip.empty()) {
      app_indicator_set_title(indicator, options.tooltip.c_str());
    }
    app_indicator_set_menu(indicator, GTK_MENU(state->menu));
    g_object_ref_sink(indicator);
    tray_map().emplace(options.id, std::move(state));
    return {};
  }
  logger()->debug("AppIndicator unavailable, falling back to GtkStatusIcon");
#endif

  GtkStatusIcon* icon = gtk_status_icon_new();
  if (icon == nullptr) {
    return unexpected(Error::runtime("failed to create the tray icon"));
  }
  state->icon = icon;
  if (!options.icon.empty()) {
    gtk_status_icon_set_from_file(icon, options.icon.c_str());
  } else {
    gtk_status_icon_set_from_icon_name(icon, "application-x-executable");
  }
  if (!options.tooltip.empty()) {
    gtk_status_icon_set_tooltip_text(icon, options.tooltip.c_str());
  }
  g_signal_connect(icon, "popup-menu", G_CALLBACK(on_tray_popup_menu), state.get());
  g_signal_connect(icon, "activate", G_CALLBACK(on_tray_activated), state.get());
  gtk_status_icon_set_visible(icon, TRUE);
  tray_map().emplace(options.id, std::move(state));
  return {};
}

Result<void> remove_tray(const std::string& id) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
#if defined(TAURI_HAS_APPINDICATOR)
  if (state->indicator != nullptr) {
    app_indicator_set_status(state->indicator, APP_INDICATOR_STATUS_PASSIVE);
    g_object_unref(state->indicator);
    state->indicator = nullptr;
  }
#endif
  if (state->icon != nullptr) {
    gtk_status_icon_set_visible(state->icon, FALSE);
    g_object_unref(state->icon);
  }
  if (state->menu != nullptr) gtk_widget_destroy(state->menu);
  for (GtkWidget* retired : state->retired_menus) {
    if (retired != nullptr) gtk_widget_destroy(retired);
  }
  tray_map().erase(id);
  return {};
}

Result<void> set_tray_menu(const std::string& id, const Menu& menu,
                           TrayMenuClickCallback menu_callback) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  state->menu_callback = std::move(menu_callback);
  GtkWidget* previous = state->menu;
  build_tray_menu(state, menu);
#if defined(TAURI_HAS_APPINDICATOR)
  if (state->indicator != nullptr) {
    app_indicator_set_menu(state->indicator, GTK_MENU(state->menu));
  }
#endif
  if (previous != nullptr) state->retired_menus.push_back(previous);
  return {};
}

Result<void> set_tray_tooltip(const std::string& id, const std::string& tooltip) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
#if defined(TAURI_HAS_APPINDICATOR)
  if (state->indicator != nullptr) {
    app_indicator_set_title(state->indicator, tooltip.c_str());
    return {};
  }
#endif
  if (state->icon != nullptr) gtk_status_icon_set_tooltip_text(state->icon, tooltip.c_str());
  return {};
}

Result<void> set_tray_visible(const std::string& id, bool visible) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  state->visible = visible;
#if defined(TAURI_HAS_APPINDICATOR)
  if (state->indicator != nullptr) {
    app_indicator_set_status(state->indicator,
                             visible ? APP_INDICATOR_STATUS_ACTIVE : APP_INDICATOR_STATUS_PASSIVE);
    return {};
  }
#endif
  if (state->icon != nullptr) gtk_status_icon_set_visible(state->icon, visible ? TRUE : FALSE);
  return {};
}

Result<void> set_tray_icon(const std::string& id, const std::string& icon) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
#if defined(TAURI_HAS_APPINDICATOR)
  if (state->indicator != nullptr) {
    app_indicator_set_icon_full(state->indicator,
                                icon.empty() ? "application-x-executable" : icon.c_str(), "");
    return {};
  }
#endif
  if (state->icon != nullptr) {
    if (icon.empty()) {
      gtk_status_icon_set_from_icon_name(state->icon, "application-x-executable");
    } else {
      gtk_status_icon_set_from_file(state->icon, icon.c_str());
    }
  }
  return {};
}

bool tray_is_visible(const std::string& id) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  return state != nullptr && state->visible;
}

// ---------------------------------------------------------------------------
// Global shortcuts: X11 XGrabKey or xdg-desktop-portal GlobalShortcuts
// ---------------------------------------------------------------------------

#if defined(TAURI_HAS_X11)

namespace {

struct X11Shortcut {
  KeyCode keycode = 0;
  unsigned int modifiers = 0;
  std::string accelerator;
  std::function<void()> handler;
};

std::vector<X11Shortcut>& x11_shortcuts() {
  static std::vector<X11Shortcut> shortcuts;
  return shortcuts;
}

std::mutex& x11_mutex() {
  static std::mutex mutex;
  return mutex;
}

bool x11_available() {
  GdkDisplay* display = gdk_display_get_default();
  return display != nullptr && GDK_IS_X11_DISPLAY(display);
}

Display* x11_display() { return GDK_DISPLAY_XDISPLAY(gdk_display_get_default()); }

const unsigned int kModifierMask = ShiftMask | ControlMask | Mod1Mask | Mod4Mask;
const unsigned int kLockMasks[] = {0U, LockMask, Mod2Mask, LockMask | Mod2Mask};

GdkFilterReturn x11_shortcut_filter(GdkXEvent* xevent, GdkEvent*, gpointer) {
  auto* event = static_cast<XEvent*>(xevent);
  if (event->type != KeyPress) return GDK_FILTER_CONTINUE;
  const unsigned int state = event->xkey.state & kModifierMask;
  std::function<void()> handler;
  {
    std::lock_guard<std::mutex> lock(x11_mutex());
    for (const auto& shortcut : x11_shortcuts()) {
      if (shortcut.keycode == event->xkey.keycode && shortcut.modifiers == state) {
        handler = shortcut.handler;
        break;
      }
    }
  }
  if (!handler) return GDK_FILTER_CONTINUE;
  handler();
  return GDK_FILTER_REMOVE;
}

Result<KeyCode> x11_keycode(const std::string& key) {
  static const std::unordered_map<std::string, const char*> kNamedKeys = {
      {"Enter", "Return"},
      {"Escape", "Escape"},
      {"Space", "space"},
      {"Tab", "Tab"},
      {"Backspace", "BackSpace"},
      {"Delete", "Delete"},
      {"Insert", "Insert"},
      {"Left", "Left"},
      {"Right", "Right"},
      {"Up", "Up"},
      {"Down", "Down"},
      {"Home", "Home"},
      {"End", "End"},
      {"PageUp", "Prior"},
      {"PageDown", "Next"},
      {"Comma", "comma"},
      {"Period", "period"},
      {"Slash", "slash"},
      {"Semicolon", "semicolon"},
      {"Quote", "apostrophe"},
      {"BracketLeft", "bracketleft"},
      {"BracketRight", "bracketright"},
      {"Minus", "minus"},
      {"Equal", "equal"},
      {"Backquote", "grave"},
      {"Backslash", "backslash"},
      {"Plus", "plus"},
  };
  std::string name = key;
  auto it = kNamedKeys.find(key);
  if (it != kNamedKeys.end()) name = it->second;
  const KeySym symbol = XStringToKeysym(name.c_str());
  if (symbol == NoSymbol) {
    return unexpected(Error::unsupported("unsupported accelerator key `" + key + "`"));
  }
  const KeyCode keycode = XKeysymToKeycode(x11_display(), symbol);
  if (keycode == 0) {
    return unexpected(Error::unsupported("unsupported accelerator key `" + key + "`"));
  }
  return keycode;
}

unsigned int x11_modifiers(const Accelerator& accelerator) {
  unsigned int modifiers = 0;
  if (accelerator.shift) modifiers |= ShiftMask;
  if (accelerator.control || accelerator.command_or_control) modifiers |= ControlMask;
  if (accelerator.alt) modifiers |= Mod1Mask;
  if (accelerator.meta) modifiers |= Mod4Mask;
  return modifiers;
}

}  // namespace

Result<void> x11_register_global_shortcut(const std::string& accelerator,
                                          std::function<void()> handler) {
  if (!x11_available()) {
    return unexpected(Error::unsupported("X11 is not the active display backend"));
  }
  auto parsed = parse_accelerator(accelerator);
  if (!parsed) return unexpected(parsed.error());
  auto keycode = x11_keycode(parsed->key);
  if (!keycode) return unexpected(keycode.error());
  const unsigned int modifiers = x11_modifiers(*parsed);

  std::lock_guard<std::mutex> lock(x11_mutex());
  auto& shortcuts = x11_shortcuts();
  if (std::any_of(shortcuts.begin(), shortcuts.end(), [&](const X11Shortcut& shortcut) {
        return shortcut.accelerator == accelerator;
      })) {
    return unexpected(Error::invalid_args("shortcut `" + accelerator + "` is already registered"));
  }

  static std::once_flag filter_once;
  std::call_once(filter_once, [] { gdk_window_add_filter(nullptr, x11_shortcut_filter, nullptr); });

  Display* display = x11_display();
  const Window root = DefaultRootWindow(display);
  for (unsigned int lock_mask : kLockMasks) {
    XGrabKey(display, *keycode, modifiers | lock_mask, root, True, GrabModeAsync, GrabModeAsync);
  }
  XSync(display, False);

  X11Shortcut shortcut;
  shortcut.keycode = *keycode;
  shortcut.modifiers = modifiers;
  shortcut.accelerator = accelerator;
  shortcut.handler = std::move(handler);
  shortcuts.push_back(std::move(shortcut));
  return {};
}

Result<void> x11_unregister_global_shortcut(const std::string& accelerator) {
  std::lock_guard<std::mutex> lock(x11_mutex());
  auto& shortcuts = x11_shortcuts();
  auto it = std::find_if(shortcuts.begin(), shortcuts.end(), [&](const X11Shortcut& shortcut) {
    return shortcut.accelerator == accelerator;
  });
  if (it == shortcuts.end()) {
    return unexpected(Error::not_found("shortcut `" + accelerator + "` is not registered"));
  }
  Display* display = x11_display();
  const Window root = DefaultRootWindow(display);
  for (unsigned int lock_mask : kLockMasks) {
    XUngrabKey(display, it->keycode, it->modifiers | lock_mask, root);
  }
  XSync(display, False);
  shortcuts.erase(it);
  return {};
}

void x11_unregister_all_global_shortcuts() {
  std::lock_guard<std::mutex> lock(x11_mutex());
  auto& shortcuts = x11_shortcuts();
  if (shortcuts.empty()) return;
  if (!x11_available()) {
    shortcuts.clear();
    return;
  }
  Display* display = x11_display();
  const Window root = DefaultRootWindow(display);
  for (const auto& shortcut : shortcuts) {
    for (unsigned int lock_mask : kLockMasks) {
      XUngrabKey(display, shortcut.keycode, shortcut.modifiers | lock_mask, root);
    }
  }
  XSync(display, False);
  shortcuts.clear();
}

#endif  // TAURI_HAS_X11

#if defined(GDK_WINDOWING_WAYLAND)

namespace {

constexpr const char* kPortalBus = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath = "/org/freedesktop/portal/desktop";
constexpr const char* kGlobalShortcutsInterface = "org.freedesktop.portal.GlobalShortcuts";
constexpr const char* kRequestInterface = "org.freedesktop.portal.Request";
constexpr const char* kSessionInterface = "org.freedesktop.portal.Session";

struct PortalState {
  std::mutex mutex;
  GDBusConnection* connection = nullptr;
  std::string session_handle;
  guint activated_subscription = 0;
  std::unordered_map<std::string, std::function<void()>> handlers;
};

PortalState& portal_state() {
  static PortalState state;
  return state;
}

bool wayland_display_available() {
  GdkDisplay* display = gdk_display_get_default();
  return display != nullptr && GDK_IS_WAYLAND_DISPLAY(display);
}

std::string portal_key_name(std::string_view key) {
  static const std::unordered_map<std::string, const char*> kNamed = {
      {"Enter", "ENTER"},   {"Escape", "ESC"},          {"Space", "SPACE"},
      {"Tab", "TAB"},       {"Backspace", "BACKSPACE"}, {"Delete", "DELETE"},
      {"Insert", "INSERT"}, {"Left", "LEFT"},           {"Right", "RIGHT"},
      {"Up", "UP"},         {"Down", "DOWN"},           {"Home", "HOME"},
      {"End", "END"},       {"PageUp", "PAGEUP"},       {"PageDown", "PAGEDOWN"},
  };
  if (key.size() == 1) {
    const char character = key.front();
    if ((character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9')) {
      return std::string(1, character);
    }
    if (character >= 'a' && character <= 'z') {
      return std::string(1, static_cast<char>(character - 'a' + 'A'));
    }
  }
  if (key.size() >= 2 && key.front() == 'F') {
    const int number = std::atoi(std::string(key.substr(1)).c_str());
    if (number >= 1 && number <= 24) return std::string(key);
  }
  auto it = kNamed.find(std::string(key));
  if (it == kNamed.end()) return {};
  return it->second;
}

std::string portal_trigger(const Accelerator& accelerator) {
  std::string trigger;
  const auto append = [&trigger](const char* part) {
    if (!trigger.empty()) trigger += '+';
    trigger += part;
  };
  if (accelerator.control || accelerator.command_or_control) append("CTRL");
  if (accelerator.shift) append("SHIFT");
  if (accelerator.alt) append("ALT");
  if (accelerator.meta) append("LOGO");
  const std::string key = portal_key_name(accelerator.key);
  if (key.empty()) return {};
  append(key.c_str());
  return trigger;
}

void portal_activated(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*,
                      GVariant* parameters, gpointer) {
  const char* session = nullptr;
  const char* shortcut_id = nullptr;
  guint64 timestamp = 0;
  GVariant* options = nullptr;
  g_variant_get(parameters, "(&o&st@a{sv})", &session, &shortcut_id, &timestamp, &options);
  (void)session;
  (void)timestamp;
  std::function<void()> handler;
  {
    PortalState& state = portal_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    auto it = state.handlers.find(shortcut_id != nullptr ? shortcut_id : "");
    if (it != state.handlers.end()) handler = it->second;
  }
  if (options != nullptr) g_variant_unref(options);
  if (handler) {
    try {
      handler();
    } catch (const std::exception& error) {
      logger()->error("global shortcut handler failed: {}", error.what());
    }
  }
}

struct PortalResponseContext {
  bool done = false;
  guint32 response = 1;
};

void portal_response(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*,
                     GVariant* parameters, gpointer user_data) {
  auto* context = static_cast<PortalResponseContext*>(user_data);
  guint32 response = 1;
  GVariant* results = nullptr;
  g_variant_get(parameters, "(u@a{sv})", &response, &results);
  context->response = response;
  context->done = true;
  if (results != nullptr) g_variant_unref(results);
}

std::string next_portal_token() {
  static std::atomic<unsigned> counter{0};
  return "tauri_cpp_" + std::to_string(++counter);
}

bool ensure_portal_session() {
  PortalState& state = portal_state();
  if (state.connection != nullptr) return true;

  GError* error = nullptr;
  GDBusConnection* connection = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &error);
  if (connection == nullptr) {
    g_clear_error(&error);
    return false;
  }

  GVariantBuilder options;
  g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&options, "{sv}", "session_handle_token",
                        g_variant_new_string(next_portal_token().c_str()));
  GVariant* reply = g_dbus_connection_call_sync(
      connection, kPortalBus, kPortalPath, kGlobalShortcutsInterface, "CreateSession",
      g_variant_new("(a{sv})", &options), G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 3000,
      nullptr, &error);
  if (reply == nullptr) {
    logger()->debug("GlobalShortcuts CreateSession failed: {}",
                    error != nullptr ? error->message : "unknown error");
    g_clear_error(&error);
    g_object_unref(connection);
    return false;
  }
  const char* handle = nullptr;
  g_variant_get(reply, "(&o)", &handle);
  state.session_handle = handle != nullptr ? handle : "";
  g_variant_unref(reply);
  if (state.session_handle.empty()) {
    g_object_unref(connection);
    return false;
  }
  state.connection = connection;
  state.activated_subscription = g_dbus_connection_signal_subscribe(
      connection, kPortalBus, kGlobalShortcutsInterface, "Activated", state.session_handle.c_str(),
      nullptr, G_DBUS_SIGNAL_FLAGS_NONE, &portal_activated, nullptr, nullptr);
  return true;
}

Result<void> portal_register_global_shortcut(const std::string& accelerator,
                                             std::function<void()> handler) {
  PortalState& state = portal_state();
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.handlers.find(accelerator) != state.handlers.end()) {
      return unexpected(
          Error::invalid_args("shortcut `" + accelerator + "` is already registered"));
    }
  }
  if (!ensure_portal_session()) {
    return unexpected(
        Error::unsupported("xdg-desktop-portal GlobalShortcuts is not available on this desktop"));
  }

  auto parsed = parse_accelerator(accelerator);
  if (!parsed) return unexpected(parsed.error());
  const std::string trigger = portal_trigger(*parsed);

  GVariantBuilder shortcuts;
  g_variant_builder_init(&shortcuts, G_VARIANT_TYPE("a(sa{sv})"));
  g_variant_builder_open(&shortcuts, G_VARIANT_TYPE("(sa{sv})"));
  g_variant_builder_add(&shortcuts, "s", accelerator.c_str());
  g_variant_builder_open(&shortcuts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&shortcuts, "{sv}", "description",
                        g_variant_new_string(accelerator.c_str()));
  if (!trigger.empty()) {
    g_variant_builder_add(&shortcuts, "{sv}", "preferred_trigger",
                          g_variant_new_string(trigger.c_str()));
  }
  g_variant_builder_close(&shortcuts);
  g_variant_builder_close(&shortcuts);

  GVariantBuilder options;
  g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&options, "{sv}", "handle_token",
                        g_variant_new_string(next_portal_token().c_str()));

  GError* error = nullptr;
  GVariant* reply = g_dbus_connection_call_sync(
      state.connection, kPortalBus, kPortalPath, kGlobalShortcutsInterface, "BindShortcuts",
      g_variant_new("(oa(sa{sv})sa{sv})", state.session_handle.c_str(), &shortcuts, "", &options),
      G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, &error);
  if (reply == nullptr) {
    const std::string message = error != nullptr ? error->message : "BindShortcuts failed";
    g_clear_error(&error);
    return unexpected(Error::runtime("failed to bind the global shortcut: " + message));
  }
  const char* request_handle = nullptr;
  g_variant_get(reply, "(&o)", &request_handle);
  const std::string request_path = request_handle != nullptr ? request_handle : "";
  g_variant_unref(reply);

  PortalResponseContext response;
  const guint subscription = g_dbus_connection_signal_subscribe(
      state.connection, kPortalBus, kRequestInterface, "Response", request_path.c_str(), nullptr,
      G_DBUS_SIGNAL_FLAGS_NONE, &portal_response, &response, nullptr);
  const gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (!response.done && g_get_monotonic_time() < deadline) {
    g_main_context_iteration(nullptr, FALSE);
    g_usleep(1000);
  }
  g_dbus_connection_signal_unsubscribe(state.connection, subscription);
  if (!response.done || response.response != 0) {
    return unexpected(Error::unsupported(
        "the desktop portal rejected or did not answer the global shortcut binding"));
  }

  {
    std::lock_guard<std::mutex> lock(state.mutex);
    state.handlers[accelerator] = std::move(handler);
  }
  return {};
}

Result<void> portal_unregister_global_shortcut(const std::string& accelerator) {
  PortalState& state = portal_state();
  std::lock_guard<std::mutex> lock(state.mutex);
  auto it = state.handlers.find(accelerator);
  if (it == state.handlers.end()) {
    return unexpected(Error::not_found("shortcut `" + accelerator + "` is not registered"));
  }
  // The portal has no unbind method; dropping the handler keeps the binding
  // alive until the session is closed.
  state.handlers.erase(it);
  return {};
}

void portal_unregister_all_global_shortcuts() {
  PortalState& state = portal_state();
  GDBusConnection* connection = nullptr;
  std::string session;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    connection = state.connection;
    session = state.session_handle;
    state.handlers.clear();
    if (state.activated_subscription != 0 && connection != nullptr) {
      g_dbus_connection_signal_unsubscribe(connection, state.activated_subscription);
      state.activated_subscription = 0;
    }
    state.connection = nullptr;
    state.session_handle.clear();
  }
  if (connection == nullptr) return;
  if (!session.empty()) {
    GError* error = nullptr;
    GVariant* reply = g_dbus_connection_call_sync(connection, kPortalBus, session.c_str(),
                                                  kSessionInterface, "Close", nullptr, nullptr,
                                                  G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, &error);
    if (reply != nullptr) {
      g_variant_unref(reply);
    } else {
      g_clear_error(&error);
    }
  }
  g_object_unref(connection);
}

}  // namespace

#endif  // GDK_WINDOWING_WAYLAND

Result<void> register_global_shortcut(const std::string& accelerator,
                                      std::function<void()> handler) {
#if defined(TAURI_HAS_X11)
  if (x11_available()) return x11_register_global_shortcut(accelerator, std::move(handler));
#endif
#if defined(GDK_WINDOWING_WAYLAND)
  if (wayland_display_available()) {
    return portal_register_global_shortcut(accelerator, std::move(handler));
  }
#endif
  return unexpected(Error::unsupported(
      "global shortcuts require X11 or a Wayland xdg-desktop-portal GlobalShortcuts backend"));
}

Result<void> unregister_global_shortcut(const std::string& accelerator) {
#if defined(TAURI_HAS_X11)
  if (x11_available()) return x11_unregister_global_shortcut(accelerator);
#endif
#if defined(GDK_WINDOWING_WAYLAND)
  if (wayland_display_available()) return portal_unregister_global_shortcut(accelerator);
#endif
  return unexpected(Error::unsupported(
      "global shortcuts require X11 or a Wayland xdg-desktop-portal GlobalShortcuts backend"));
}

void unregister_all_global_shortcuts() {
#if defined(TAURI_HAS_X11)
  x11_unregister_all_global_shortcuts();
#endif
#if defined(GDK_WINDOWING_WAYLAND)
  portal_unregister_all_global_shortcuts();
#endif
}

Result<void> set_window_menu(void* native_window, const Menu& menu, MenuClickCallback callback) {
  GtkWidget* window = static_cast<GtkWidget*>(native_window);
  if (window == nullptr) return unexpected(Error::window("invalid window"));
  std::lock_guard<std::mutex> window_lock(window_entries_mutex());
  auto& entries = window_entries();
  auto it = entries.find(window);
  if (it == entries.end()) return unexpected(Error::window("unknown window"));
  it->second.has_window_menu = true;
  it->second.window_menu = menu;
  it->second.window_callback = std::move(callback);
  LinuxMenuState& state = menu_state();
  std::lock_guard<std::mutex> menu_lock(state.mutex);
  rebuild_window_menu_locked(it->second);
  return {};
}

Result<void> remove_window_menu(void* native_window) {
  GtkWidget* window = static_cast<GtkWidget*>(native_window);
  if (window == nullptr) return unexpected(Error::window("invalid window"));
  std::lock_guard<std::mutex> window_lock(window_entries_mutex());
  auto& entries = window_entries();
  auto it = entries.find(window);
  if (it == entries.end()) return unexpected(Error::window("unknown window"));
  it->second.has_window_menu = false;
  it->second.window_menu = Menu();
  it->second.window_callback = nullptr;
  LinuxMenuState& state = menu_state();
  std::lock_guard<std::mutex> menu_lock(state.mutex);
  rebuild_window_menu_locked(it->second);
  return {};
}
}  // namespace tauri::detail
