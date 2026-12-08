// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Application menu bar, mirroring `tauri::menu`.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tauri/error.hpp"
#include "tauri/json.hpp"

namespace tauri {

/// Unique identifier of a menu entry (also used in menu events).
using MenuId = std::string;

/// Keyboard accelerator (`"Ctrl+O"`, `"CmdOrCtrl+Shift+S"`, `"F5"`).
struct Accelerator {
  bool control = false;
  bool shift = false;
  bool alt = false;
  bool meta = false;
  /// `CmdOrCtrl` maps to Cmd on macOS and Ctrl elsewhere; kept separate so a
  /// single menu definition works on every platform.
  bool command_or_control = false;
  /// Normalized key name: `A`..`Z`, `0`..`9`, `F1`..`F24`, `Enter`, `Escape`,
  /// `Space`, `Tab`, `Backspace`, `Delete`, `Left`, `Right`, `Up`, `Down`.
  std::string key;
};

/// Parses an accelerator string. Returns an error for unknown keys.
Result<Accelerator> parse_accelerator(std::string_view accelerator);

/// Renders an accelerator back to display text (`"Ctrl+Shift+S"`).
std::string accelerator_text(const Accelerator& accelerator);

/// One entry of a menu.
struct MenuItem {
  enum class Kind { Normal, Check, Separator, Submenu };

  Kind kind = Kind::Normal;
  MenuId id;
  std::string text;
  Accelerator accelerator;
  bool enabled = true;
  bool checked = false;
  std::vector<MenuItem> children;

  static MenuItem normal(MenuId id, std::string text, std::string_view accelerator = {});
  static MenuItem check(MenuId id, std::string text, bool checked,
                        std::string_view accelerator = {});
  static MenuItem separator_item();
  static MenuItem submenu(std::string text, std::vector<MenuItem> children);
};

/// A menu tree. Empty menus are ignored by the platform backends.
class Menu {
 public:
  Menu() = default;
  explicit Menu(std::vector<MenuItem> items) : items_(std::move(items)) {}

  static Menu with_items(std::vector<MenuItem> items) { return Menu(std::move(items)); }

  /// A conventional application menu (About/Quit/Edit/Window) for the platform.
  static Menu default_app_menu();

  [[nodiscard]] const std::vector<MenuItem>& items() const noexcept { return items_; }
  [[nodiscard]] bool empty() const noexcept { return items_.empty(); }
  [[nodiscard]] std::size_t size() const noexcept;
  [[nodiscard]] const MenuItem* find(const MenuId& id) const;

 private:
  std::vector<MenuItem> items_;
};

/// Builds a menu from the JSON shape used by the `plugin:menu|*` commands:
///   [{ "id": "quit", "text": "Quit", "accelerator": "CmdOrCtrl+Q" },
///    { "separator": true },
///    { "text": "Edit", "items": [ ... ] }]
Result<Menu> menu_from_json(const JsonRef& items);

/// Called with the id of the clicked entry.
using MenuEventHandler = std::function<void(const MenuId&)>;

}  // namespace tauri
