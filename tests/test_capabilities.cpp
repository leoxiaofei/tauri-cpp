// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "tauri/capabilities.hpp"
#include "tauri/config.hpp"
#include "tauri/path.hpp"

namespace {

tauri::Capability parse_capability(const char* json) {
  auto document = tauri::Json::parse(json);
  REQUIRE(document.has_value());
  auto capability = tauri::Capability::from_json(document->ref());
  REQUIRE(capability.has_value());
  return *capability;
}

tauri::Config parse_config(const char* json) {
  auto config = tauri::Config::parse(json);
  REQUIRE(config.has_value());
  return *config;
}

}  // namespace

TEST_CASE("capability parsing") {
  auto capability = parse_capability(R"({
    "identifier": "main",
    "description": "main window",
    "windows": ["main", "settings"],
    "permissions": ["core:event:default", "fs:allow-read-text-file"]
  })");
  CHECK(capability.identifier == "main");
  CHECK(capability.windows.size() == 2);
  CHECK(capability.permissions.size() == 2);
  CHECK(capability.applies_to_window("main"));
  CHECK(capability.applies_to_window("settings"));
  CHECK_FALSE(capability.applies_to_window("other"));

  auto wildcard = parse_capability(R"({"identifier": "all", "windows": ["*"]})");
  CHECK(wildcard.applies_to_window("anything"));

  auto defaults = parse_capability(R"({"identifier": "defaults"})");
  CHECK(defaults.windows.size() == 1);
  CHECK(defaults.windows.front() == "*");
}

TEST_CASE("capability scoped permissions parse path arrays") {
  auto capability = parse_capability(R"({
    "identifier": "scoped",
    "permissions": [
      { "identifier": "fs:allow-read-text-file",
        "allow": [{ "path": "$TEMP/**" }],
        "deny": [{ "path": "$TEMP/secret/**" }] }
    ]
  })");
  REQUIRE(capability.scoped.size() == 1);
  CHECK(capability.scoped[0].identifier == "fs:allow-read-text-file");
  CHECK(capability.scoped[0].scope.allow.size() == 1);
  CHECK(capability.scoped[0].scope.deny.size() == 1);
}

TEST_CASE("capability set allows commands by window and permission") {
  auto config = parse_config(R"({
    "app": {
      "security": {
        "capabilities": [
          { "identifier": "main", "windows": ["main"], "permissions": [
              "core:event:default",
              "core:window:allow-set-title",
              "fs:default"
          ] }
        ]
      }
    }
  })");
  const tauri::CapabilitySet capabilities = tauri::CapabilitySet::from_config(config);
  REQUIRE(capabilities.active());

  CHECK(capabilities.allows("plugin:event|listen", "main"));
  CHECK(capabilities.allows("plugin:window|set_title", "main"));
  CHECK(capabilities.allows("plugin:fs|read_text_file", "main"));
  CHECK_FALSE(capabilities.allows("plugin:fs|read_text_file", "settings"));
  CHECK_FALSE(capabilities.allows("plugin:clipboard|read_text", "main"));
  CHECK_FALSE(capabilities.allows("plugin:window|close", "main"));
  // Application commands are not gated (Tauri v2 behaviour).
  CHECK(capabilities.allows("greet", "main"));
}

TEST_CASE("capability sets without configuration allow everything") {
  auto config = parse_config(R"({"app": {"windows": []}})");
  const tauri::CapabilitySet capabilities = tauri::CapabilitySet::from_config(config);
  CHECK_FALSE(capabilities.active());
  CHECK(capabilities.allows("plugin:fs|remove", "whatever"));
}

TEST_CASE("fs scopes allow and deny paths") {
  auto config = parse_config(R"({
    "productName": "CapabilityTest",
    "app": {
      "security": {
        "capabilities": [
          { "identifier": "main", "windows": ["main"], "permissions": [
            { "identifier": "fs:allow-read-text-file",
              "allow": [{ "path": "$TEMP" }, { "path": "$TEMP/**" }],
              "deny": [{ "path": "$TEMP/secret/**" }] }
          ] }
        ]
      }
    }
  })");
  const tauri::CapabilitySet capabilities = tauri::CapabilitySet::from_config(config);
  const tauri::path::PathResolver resolver("CapabilityTest", "0.1.0");
  const std::filesystem::path temp = resolver.temp_dir();

  CHECK(capabilities.allows("plugin:fs|read_text_file", "main"));
  auto allowed =
      capabilities.allows_path("plugin:fs|read_text_file", "main", temp / "notes.txt", resolver);
  REQUIRE(allowed.has_value());
  CHECK(*allowed);

  auto denied = capabilities.allows_path("plugin:fs|read_text_file", "main",
                                         temp / "secret" / "keys.txt", resolver);
  REQUIRE(denied.has_value());
  CHECK_FALSE(*denied);

  auto outside = capabilities.allows_path("plugin:fs|read_text_file", "main",
                                          resolver.home_dir() / "notes.txt", resolver);
  REQUIRE(outside.has_value());
  CHECK_FALSE(*outside);

  // Commands that are not fs, or that have no scope, report no decision.
  CHECK_FALSE(
      capabilities.allows_path("plugin:clipboard|read_text", "main", temp / "a.txt", resolver)
          .has_value());
}

TEST_CASE("fs scope normalizes parent traversal") {
  auto config = parse_config(R"({
    "productName": "CapabilityTest",
    "app": {
      "security": {
        "capabilities": [
          { "identifier": "main", "windows": ["main"], "permissions": [
            { "identifier": "fs:allow-read-text-file",
              "allow": [{ "path": "$TEMP" }, { "path": "$TEMP/**" }] }
          ] }
        ]
      }
    }
  })");
  const tauri::CapabilitySet capabilities = tauri::CapabilitySet::from_config(config);
  const tauri::path::PathResolver resolver("CapabilityTest", "0.1.0");
  const auto escaping = resolver.temp_dir() / ".." / "secret.txt";
  auto decision = capabilities.allows_path("plugin:fs|read_text_file", "main", escaping, resolver);
  REQUIRE(decision.has_value());
  CHECK_FALSE(*decision);
}

TEST_CASE("default permissions are constrained") {
  auto config = parse_config(R"({
    "app": { "security": { "capabilities": [
      { "identifier": "main", "windows": ["main"], "permissions": ["core:default", "fs:default"] }
    ] } }
  })");
  const tauri::CapabilitySet capabilities = tauri::CapabilitySet::from_config(config);
  CHECK(capabilities.allows("plugin:window|title", "main"));
  CHECK_FALSE(capabilities.allows("plugin:webview|eval", "main"));
  CHECK_FALSE(capabilities.allows("plugin:app|exit", "main"));
  CHECK(capabilities.allows("plugin:fs|read_text_file", "main"));
  CHECK_FALSE(capabilities.allows("plugin:fs|write_text_file", "main"));

  const tauri::path::PathResolver resolver("CapabilityTest", "0.1.0");
  auto outside = capabilities.allows_path("plugin:fs|read_text_file", "main",
                                          resolver.home_dir() / "secret.txt", resolver);
  REQUIRE(outside.has_value());
  CHECK_FALSE(*outside);
}

TEST_CASE("scope glob matcher") {
  CHECK(tauri::scope_pattern_matches("/tmp/**", "/tmp/a/b.txt"));
  CHECK(tauri::scope_pattern_matches("/tmp/*", "/tmp/a"));
  CHECK_FALSE(tauri::scope_pattern_matches("/tmp/*", "/tmp/a/b"));
  CHECK(tauri::scope_pattern_matches("/tmp/a?c", "/tmp/abc"));
  CHECK_FALSE(tauri::scope_pattern_matches("/tmp/a?c", "/tmp/a/c"));
  CHECK(tauri::scope_pattern_matches("C:/Data/**", "C:/Data/x/y"));
}

TEST_CASE("config loads capability files from the capabilities directory") {
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "tauri-cpp-capability-test";
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory / "capabilities");

  std::ofstream(directory / "tauri.conf.json")
      << R"({"productName":"CapTest","app":{"security":{"capabilities":["editor"]}}})";
  std::ofstream(directory / "capabilities" / "editor.json") << R"({
    "identifier": "editor",
    "windows": ["editor"],
    "permissions": ["core:event:default"]
  })";
  std::ofstream(directory / "capabilities" / "unused.json")
      << R"({"identifier":"unused","windows":["*"],"permissions":["fs:default"]})";

  auto config = tauri::Config::from_file(directory / "tauri.conf.json");
  REQUIRE(config.has_value());
  REQUIRE(config->app.capability_defs.size() == 1);
  CHECK(config->app.capability_defs.front().identifier == "editor");

  const tauri::CapabilitySet capabilities = tauri::CapabilitySet::from_config(*config);
  CHECK(capabilities.allows("plugin:event|emit", "editor"));
  CHECK_FALSE(capabilities.allows("plugin:fs|remove", "editor"));

  std::filesystem::remove_all(directory);
}
