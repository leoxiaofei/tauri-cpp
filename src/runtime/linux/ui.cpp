// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// GTK application menu bar, tray icons and global shortcuts.

#include "ui.hpp"

#include <spdlog/spdlog.h>

#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "runtime_common.hpp"
#include "tauri/log.hpp"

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

void on_menu_item_activated(GtkMenuItem* item, gpointer data) {
  (void)item;
  auto* id = static_cast<char*>(data);
  if (id != nullptr) dispatch_menu_id(id);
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
  if (!state.installed || !state.visible) return;
  GtkWidget* bar = build_menu_bar(state.menu.items());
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
};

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
  state->menu_callback = std::move(menu_callback);
  state->click_callback = std::move(click_callback);
  build_tray_menu(state.get(), options.menu);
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
  gtk_status_icon_set_visible(state->icon, FALSE);
  g_object_unref(state->icon);
  if (state->menu != nullptr) gtk_widget_destroy(state->menu);
  tray_map().erase(id);
  return {};
}

Result<void> set_tray_menu(const std::string& id, const Menu& menu,
                           TrayMenuClickCallback menu_callback) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  state->menu_callback = std::move(menu_callback);
  build_tray_menu(state, menu);
  return {};
}

Result<void> set_tray_tooltip(const std::string& id, const std::string& tooltip) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  gtk_status_icon_set_tooltip_text(state->icon, tooltip.c_str());
  return {};
}

Result<void> set_tray_visible(const std::string& id, bool visible) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  state->visible = visible;
  gtk_status_icon_set_visible(state->icon, visible ? TRUE : FALSE);
  return {};
}

Result<void> set_tray_icon(const std::string& id, const std::string& icon) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  if (icon.empty()) {
    gtk_status_icon_set_from_icon_name(state->icon, "application-x-executable");
  } else {
    gtk_status_icon_set_from_file(state->icon, icon.c_str());
  }
  return {};
}

bool tray_is_visible(const std::string& id) {
  std::lock_guard<std::mutex> lock(tray_mutex());
  TrayState* state = find_tray_locked(id);
  return state != nullptr && state->visible;
}

// ---------------------------------------------------------------------------
// Global shortcuts
// ---------------------------------------------------------------------------

Result<void> register_global_shortcut(const std::string& accelerator,
                                      std::function<void()> handler) {
  (void)accelerator;
  (void)handler;
  return unexpected(Error::unsupported(
      "global shortcuts are not implemented on Linux yet (X11/Wayland differences)"));
}

Result<void> unregister_global_shortcut(const std::string& accelerator) {
  (void)accelerator;
  return unexpected(Error::unsupported("global shortcuts are not implemented on Linux yet"));
}

void unregister_all_global_shortcuts() {}

}  // namespace tauri::detail
