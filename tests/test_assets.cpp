// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>

#include "tauri/assets.hpp"

using tauri::AssetResolver;

TEST_CASE("mime types are resolved from extensions") {
  CHECK(tauri::mime_type_for_path("index.html").rfind("text/html", 0) == 0);
  CHECK(tauri::mime_type_for_path("app.js").rfind("text/javascript", 0) == 0);
  CHECK(tauri::mime_type_for_path("style.css").rfind("text/css", 0) == 0);
  CHECK(tauri::mime_type_for_path("data.json") == "application/json");
  CHECK(tauri::mime_type_for_path("logo.SVG") == "image/svg+xml");
  CHECK(tauri::mime_type_for_path("font.woff2") == "font/woff2");
  CHECK(tauri::mime_type_for_path("module.wasm") == "application/wasm");
  CHECK(tauri::mime_type_for_path("noextension") == "application/octet-stream");
}

TEST_CASE("percent decoding") {
  CHECK(tauri::percent_decode("/hello%20world") == "/hello world");
  CHECK(tauri::percent_decode("/a%2Fb") == "/a/b");
  CHECK(tauri::percent_decode("/plain") == "/plain");
  CHECK(tauri::percent_decode("/bad%2") == "/bad%2");
  CHECK(tauri::percent_decode("/bad%zz") == "/bad%zz");
}

TEST_CASE("in-memory asset table") {
  const std::unordered_map<std::string, std::string> table = {
      {"index.html", "<h1>hello</h1>"},
      {"assets/app.js", "console.log(1)"},
  };
  AssetResolver resolver = AssetResolver::from_table(&table);
  CHECK(resolver.size() == 2);

  auto index = resolver.get("");
  REQUIRE(index.has_value());
  CHECK(index->bytes == "<h1>hello</h1>");
  CHECK(index->mime.rfind("text/html", 0) == 0);

  auto script = resolver.get("/assets/app.js");
  REQUIRE(script.has_value());
  CHECK(script->bytes == "console.log(1)");

  CHECK_FALSE(resolver.get("../secret.txt").has_value());
  CHECK_FALSE(resolver.get("missing.html").has_value());
}

TEST_CASE("directory asset resolver") {
  const auto directory = std::filesystem::temp_directory_path() / "tauri-cpp-assets-test";
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory / "assets");
  {
    std::ofstream(directory / "index.html") << "<h1>directory</h1>";
    std::ofstream(directory / "assets" / "main.js") << "export default 1";
  }

  auto resolver = AssetResolver::from_directory(directory);
  REQUIRE(resolver.has_value());
  auto index = resolver->get("/");
  REQUIRE(index.has_value());
  CHECK(index->bytes == "<h1>directory</h1>");
  auto script = resolver->get("assets/main.js");
  REQUIRE(script.has_value());
  CHECK(script->bytes == "export default 1");
  CHECK_FALSE(resolver->get("nope.txt").has_value());

  std::filesystem::remove_all(directory);
}

TEST_CASE("missing asset directory is an error") {
  auto resolver = AssetResolver::from_directory("this-directory-does-not-exist");
  CHECK_FALSE(resolver.has_value());
}
