// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Accelerators and application menus.

#include "tauri/menu.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace tauri {
namespace {

std::string to_upper(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) {
    return static_cast<char>(std::toupper(character));
  });
  return text;
}

std::string to_lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return text;
}

std::string trim(std::string text) {
  const auto not_space = [](unsigned char character) { return !std::isspace(character); };
  text.erase(text.begin(), std::find_if(text.begin(), text.end(), not_space));
  text.erase(std::find_if(text.rbegin(), text.rend(), not_space).base(), text.end());
  return text;
}

Result<std::string> normalize_key(std::string key) {
  key = trim(key);
  if (key.empty()) return unexpected(Error::invalid_args("accelerator has no key"));
  if (key.size() == 1) {
    const char character = key.front();
    if (std::isalpha(static_cast<unsigned char>(character))) return to_upper(key);
    if (std::isdigit(static_cast<unsigned char>(character))) return key;
    switch (character) {
      case ',': return "Comma";
      case '.': return "Period";
      case '/': return "Slash";
      case ';': return "Semicolon";
      case '\'': return "Quote";
      case '[': return "BracketLeft";
      case ']': return "BracketRight";
      case '-': return "Minus";
      case '=': return "Equal";
      case '`': return "Backquote";
      case '\\': return "Backslash";
      default: break;
    }
  }

  const std::string lower = to_lower(key);
  if (lower.size() >= 2 && lower.front() == 'f') {
    const std::string digits = lower.substr(1);
    if (std::all_of(digits.begin(), digits.end(),
                    [](unsigned char character) { return std::isdigit(character); })) {
      const int number = std::atoi(digits.c_str());
      if (number >= 1 && number <= 24) return "F" + std::to_string(number);
    }
  }

  if (lower == "enter" || lower == "return") return "Enter";
  if (lower == "escape" || lower == "esc") return "Escape";
  if (lower == "space" || lower == "spacebar") return "Space";
  if (lower == "tab") return "Tab";
  if (lower == "backspace") return "Backspace";
  if (lower == "delete" || lower == "del") return "Delete";
  if (lower == "insert" || lower == "ins") return "Insert";
  if (lower == "left") return "Left";
  if (lower == "right") return "Right";
  if (lower == "up") return "Up";
  if (lower == "down") return "Down";
  if (lower == "home") return "Home";
  if (lower == "end") return "End";
  if (lower == "pageup" || lower == "page_up") return "PageUp";
  if (lower == "pagedown" || lower == "page_down") return "PageDown";
  if (lower == "plus") return "Plus";
  if (lower == "minus") return "Minus";
  if (lower == "comma") return "Comma";
  if (lower == "period") return "Period";
  if (lower == "slash") return "Slash";
  return unexpected(Error::invalid_args("unknown accelerator key `" + key + "`"));
}

}  // namespace

Result<Accelerator> parse_accelerator(std::string_view accelerator) {
  Accelerator result;
  std::string text(accelerator);
  if (text.empty()) return unexpected(Error::invalid_args("empty accelerator"));

  std::vector<std::string> parts;
  std::string current;
  for (char character : text) {
    if (character == '+') {
      parts.push_back(current);
      current.clear();
    } else {
      current.push_back(character);
    }
  }
  parts.push_back(current);

  for (std::size_t index = 0; index < parts.size(); ++index) {
    const std::string part = trim(parts[index]);
    if (part.empty()) return unexpected(Error::invalid_args("malformed accelerator"));
    const std::string lower = to_lower(part);
    if (lower == "ctrl" || lower == "control") {
      result.control = true;
    } else if (lower == "shift") {
      result.shift = true;
    } else if (lower == "alt" || lower == "option") {
      result.alt = true;
    } else if (lower == "cmd" || lower == "command" || lower == "super" || lower == "meta" ||
               lower == "win") {
      result.meta = true;
    } else if (lower == "cmdorctrl" || lower == "commandorcontrol") {
      result.command_or_control = true;
    } else if (index + 1 == parts.size()) {
      auto key = normalize_key(part);
      if (!key) return unexpected(key.error());
      result.key = *key;
    } else {
      auto key = normalize_key(part);
      if (!key) return unexpected(key.error());
      result.key = *key;
    }
  }

  if (result.key.empty()) {
    return unexpected(Error::invalid_args("accelerator has no key"));
  }
  return result;
}

std::string accelerator_text(const Accelerator& accelerator) {
  std::string text;
  const auto append = [&text](const char* part) {
    if (!text.empty()) text += '+';
    text += part;
  };
  if (accelerator.control) append("Ctrl");
  if (accelerator.command_or_control) append("CmdOrCtrl");
  if (accelerator.shift) append("Shift");
  if (accelerator.alt) append("Alt");
  if (accelerator.meta) append("Cmd");
  if (!accelerator.key.empty()) {
    if (!text.empty()) text += '+';
    text += accelerator.key;
  }
  return text;
}

MenuItem MenuItem::normal(MenuId id, std::string text, std::string_view accelerator) {
  MenuItem item;
  item.kind = Kind::Normal;
  item.id = std::move(id);
  item.text = std::move(text);
  if (!accelerator.empty()) {
    auto parsed = parse_accelerator(accelerator);
    if (!parsed) throw parsed.error();
    item.accelerator = *parsed;
  }
  return item;
}

MenuItem MenuItem::check(MenuId id, std::string text, bool checked, std::string_view accelerator) {
  MenuItem item = normal(std::move(id), std::move(text), accelerator);
  item.kind = Kind::Check;
  item.checked = checked;
  return item;
}

MenuItem MenuItem::separator_item() {
  MenuItem item;
  item.kind = Kind::Separator;
  return item;
}

MenuItem MenuItem::submenu(std::string text, std::vector<MenuItem> children) {
  MenuItem item;
  item.kind = Kind::Submenu;
  item.text = std::move(text);
  item.children = std::move(children);
  return item;
}

namespace {

std::size_t count_items(const std::vector<MenuItem>& items) {
  std::size_t count = 0;
  for (const auto& item : items) {
    ++count;
    count += count_items(item.children);
  }
  return count;
}

const MenuItem* find_item(const std::vector<MenuItem>& items, const MenuId& id) {
  for (const auto& item : items) {
    if (item.id == id) return &item;
    if (const MenuItem* found = find_item(item.children, id); found != nullptr) return found;
  }
  return nullptr;
}

}  // namespace

std::size_t Menu::size() const noexcept { return count_items(items_); }

const MenuItem* Menu::find(const MenuId& id) const { return find_item(items_, id); }

Menu Menu::default_app_menu() {
  using Kind = MenuItem;
  std::vector<MenuItem> items;
  items.push_back(Kind::submenu("File", {Kind::normal("about", "About"), Kind::separator_item(),
                                         Kind::normal("quit", "Quit", "CmdOrCtrl+Q")}));
  items.push_back(Kind::submenu(
      "Edit",
      {Kind::normal("undo", "Undo", "CmdOrCtrl+Z"),
       Kind::normal("redo", "Redo", "CmdOrCtrl+Shift+Z"), Kind::separator_item(),
       Kind::normal("cut", "Cut", "CmdOrCtrl+X"), Kind::normal("copy", "Copy", "CmdOrCtrl+C"),
       Kind::normal("paste", "Paste", "CmdOrCtrl+V"), Kind::separator_item(),
       Kind::normal("select_all", "Select All", "CmdOrCtrl+A")}));
  items.push_back(Kind::submenu("Window", {Kind::normal("minimize", "Minimize", "CmdOrCtrl+M"),
                                           Kind::normal("close", "Close", "CmdOrCtrl+W")}));
  return Menu(std::move(items));
}

}  // namespace tauri

namespace tauri {

Result<Menu> menu_from_json(const JsonRef& items) {
  if (!items.valid()) return Menu();
  if (!items.is_array()) {
    return unexpected(Error::invalid_args("menu items must be an array"));
  }
  std::vector<MenuItem> parsed;
  std::function<Result<std::vector<MenuItem>>(const JsonRef&)> parse_items;
  parse_items = [&parse_items](const JsonRef& list) -> Result<std::vector<MenuItem>> {
    std::vector<MenuItem> result;
    for (JsonRef entry : list.elements()) {
      if (!entry.is_object()) {
        return unexpected(Error::invalid_args("menu item must be an object"));
      }
      if (json_bool_or(entry, "separator", false)) {
        result.push_back(MenuItem::separator_item());
        continue;
      }
      const std::string text = json_string_or(entry, "text", "");
      auto children = entry.get("items");
      if (!children.valid()) children = entry.get("submenu");
      if (children.is_array()) {
        auto parsed_children = parse_items(children);
        if (!parsed_children) return unexpected(parsed_children.error());
        result.push_back(MenuItem::submenu(text, std::move(*parsed_children)));
        continue;
      }
      std::string id = json_string_or(entry, "id", "");
      if (id.empty()) {
        return unexpected(Error::invalid_args("menu item `" + text + "` has no id"));
      }
      const std::string accelerator = json_string_or(entry, "accelerator", "");
      const bool checked = json_bool_or(entry, "checked", false);
      MenuItem item = checked ? MenuItem::check(std::move(id), text, checked, accelerator)
                              : MenuItem::normal(std::move(id), text, accelerator);
      item.enabled = json_bool_or(entry, "enabled", true);
      result.push_back(std::move(item));
    }
    return result;
  };

  auto top_level = parse_items(items);
  if (!top_level) return unexpected(top_level.error());
  parsed = std::move(*top_level);
  return Menu(std::move(parsed));
}

}  // namespace tauri
