// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <filesystem>
#include <string>

#include "tauri/path.hpp"

using tauri::path::BaseDirectory;
using tauri::path::PathResolver;

namespace {

PathResolver make_resolver() { return PathResolver("tauri-cpp-tests", "0.1.0"); }

}  // namespace

TEST_CASE("application directories are derived from the app name") {
  const auto resolver = make_resolver();
  const auto config = resolver.app_config_dir();
  const auto local = resolver.app_local_data_dir();
  CHECK_FALSE(config.empty());
  CHECK_FALSE(local.empty());
  CHECK(config.filename() == "tauri-cpp-tests");
  CHECK(local.filename() == "tauri-cpp-tests");
#if defined(_WIN32)
  CHECK(resolver.app_cache_dir().filename() == "cache");
  CHECK(resolver.app_log_dir().filename() == "logs");
#else
  CHECK_FALSE(resolver.app_cache_dir().empty());
  CHECK(resolver.app_cache_dir() != resolver.app_config_dir());
  CHECK_FALSE(resolver.app_log_dir().empty());
#endif
}

TEST_CASE("well known directories resolve") {
  const auto resolver = make_resolver();
  CHECK_FALSE(resolver.home_dir().empty());
  CHECK_FALSE(resolver.temp_dir().empty());
  CHECK_FALSE(resolver.executable_dir().empty());
  CHECK(resolver.temp_dir().is_absolute());
}

TEST_CASE("resolve appends relative paths") {
  const auto resolver = make_resolver();
  auto resolved = resolver.resolve("data.json", BaseDirectory::AppConfig);
  REQUIRE(resolved.has_value());
  CHECK(resolved->filename() == "data.json");
  CHECK(resolved->parent_path() == resolver.app_config_dir());

  auto empty = resolver.resolve("", BaseDirectory::Temp);
  REQUIRE(empty.has_value());
  CHECK(*empty == resolver.temp_dir());
}

TEST_CASE("unknown folder ids are rejected") {
  CHECK_FALSE(tauri::path::known_folder("not-a-folder").has_value());
  CHECK(tauri::path::known_folder("local_app_data").has_value());
}
