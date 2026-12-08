// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <string>

#include "tauri/json.hpp"
#include "tauri/menu.hpp"

using tauri::Accelerator;
using tauri::Menu;
using tauri::MenuItem;

TEST_CASE("accelerators parse modifiers and keys") {
  auto accelerator = tauri::parse_accelerator("Ctrl+Shift+S");
  REQUIRE(accelerator.has_value());
  CHECK(accelerator->control);
  CHECK(accelerator->shift);
  CHECK_FALSE(accelerator->alt);
  CHECK(accelerator->key == "S");

  auto command = tauri::parse_accelerator("CmdOrCtrl+Q");
  REQUIRE(command.has_value());
  CHECK(command->command_or_control);
  CHECK(command->key == "Q");

  auto function_key = tauri::parse_accelerator("F5");
  REQUIRE(function_key.has_value());
  CHECK(function_key->key == "F5");
  CHECK_FALSE(function_key->control);

  auto named = tauri::parse_accelerator("Alt+Enter");
  REQUIRE(named.has_value());
  CHECK(named->alt);
  CHECK(named->key == "Enter");
}

TEST_CASE("invalid accelerators are rejected") {
  CHECK_FALSE(tauri::parse_accelerator("").has_value());
  CHECK_FALSE(tauri::parse_accelerator("Ctrl+").has_value());
  CHECK_FALSE(tauri::parse_accelerator("NotAKey").has_value());
  CHECK_FALSE(tauri::parse_accelerator("F99").has_value());
}

TEST_CASE("accelerator text round trips") {
  auto accelerator = tauri::parse_accelerator("CmdOrCtrl+Shift+Z");
  REQUIRE(accelerator.has_value());
  CHECK(tauri::accelerator_text(*accelerator) == "CmdOrCtrl+Shift+Z");

  auto plain = tauri::parse_accelerator("F12");
  REQUIRE(plain.has_value());
  CHECK(tauri::accelerator_text(*plain) == "F12");
}

TEST_CASE("menu items and lookup") {
  Menu menu =
      Menu::with_items({MenuItem::submenu("File", {MenuItem::normal("quit", "Quit", "CmdOrCtrl+Q"),
                                                   MenuItem::separator_item()}),
                        MenuItem::normal("help", "Help")});
  REQUIRE(menu.find("quit") != nullptr);
  CHECK(menu.find("quit")->text == "Quit");
  CHECK(menu.find("missing") == nullptr);
  CHECK_FALSE(menu.empty());
  CHECK(menu.size() == 4);
}

TEST_CASE("default application menu contains standard entries") {
  const Menu menu = Menu::default_app_menu();
  CHECK(menu.find("quit") != nullptr);
  CHECK(menu.find("copy") != nullptr);
  CHECK(menu.find("close") != nullptr);
  CHECK(menu.items().size() >= 3);
}

TEST_CASE("menu_from_json builds nested menus") {
  auto document = tauri::Json::parse(R"([
    {"id": "quit", "text": "Quit", "accelerator": "CmdOrCtrl+Q"},
    {"separator": true},
    {"text": "Edit", "items": [
      {"id": "copy", "text": "Copy", "accelerator": "CmdOrCtrl+C"},
      {"id": "flag", "text": "Flag", "checked": true, "enabled": false}
    ]}
  ])");
  REQUIRE(document.has_value());
  auto menu = tauri::menu_from_json(document->ref());
  REQUIRE(menu.has_value());
  CHECK(menu->size() == 5);
  REQUIRE(menu->find("copy") != nullptr);
  CHECK(menu->find("copy")->accelerator.key == "C");
  REQUIRE(menu->find("flag") != nullptr);
  CHECK(menu->find("flag")->kind == tauri::MenuItem::Kind::Check);
  CHECK(menu->find("flag")->checked);
  CHECK_FALSE(menu->find("flag")->enabled);
  CHECK(menu->find("quit") != nullptr);
}

TEST_CASE("menu_from_json rejects malformed input") {
  auto not_array = tauri::Json::parse(R"({"id": "x"})");
  REQUIRE(not_array.has_value());
  CHECK_FALSE(tauri::menu_from_json(not_array->ref()).has_value());

  auto missing_id = tauri::Json::parse(R"([{"text": "No id"}])");
  REQUIRE(missing_id.has_value());
  CHECK_FALSE(tauri::menu_from_json(missing_id->ref()).has_value());
}
