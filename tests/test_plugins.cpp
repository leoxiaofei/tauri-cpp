// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "tauri/command.hpp"
#include "tauri/ipc.hpp"
#include "tauri/json.hpp"
#include "tauri/plugins/fs.hpp"

using tauri::CommandContext;
using tauri::CommandRegistry;
using tauri::Json;
using tauri::JsonRef;
using tauri::JsonWriter;
using tauri::Response;
using tauri::ResponseSender;

namespace {

Json payload(const std::function<void(JsonWriter&)>& build) {
  JsonWriter writer;
  writer.begin_object();
  build(writer);
  writer.end_object();
  auto parsed = Json::parse(writer.dump());
  REQUIRE(parsed.has_value());
  return std::move(*parsed);
}

struct Invocation {
  bool handled = false;
  Response response;
};

Invocation invoke(const CommandRegistry& registry, std::string_view command,
                  const Json& arguments) {
  CommandContext context;
  Invocation result;
  ResponseSender sender([&result](Response response) { result.response = std::move(response); });
  result.handled = registry.invoke(command, context, arguments.ref(), sender);
  return result;
}

std::filesystem::path make_temp_directory() {
  auto directory = std::filesystem::temp_directory_path() / "tauri-cpp-plugin-test";
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory);
  return directory;
}

std::string forward_slashes(const std::filesystem::path& path) {
  std::string text = path.generic_string();
  return text;
}

}  // namespace

TEST_CASE("fs plugin writes, reads and removes files") {
  const auto directory = make_temp_directory();
  tauri::plugins::FsPlugin plugin;
  const CommandRegistry registry = plugin.commands();
  CHECK(registry.size() >= 10);

  const auto file = directory / "hello.txt";
  const Json write_arguments = payload([&](JsonWriter& writer) {
    writer.key("path").string(forward_slashes(file));
    writer.key("contents").string("hello from the fs plugin");
  });
  const auto written = invoke(registry, "write_text_file", write_arguments);
  REQUIRE(written.handled);
  CHECK(written.response.ok);

  const Json read_arguments =
      payload([&](JsonWriter& writer) { writer.key("path").string(forward_slashes(file)); });
  const auto read = invoke(registry, "read_text_file", read_arguments);
  REQUIRE(read.handled);
  CHECK(read.response.ok);
  CHECK(read.response.body == "\"hello from the fs plugin\"");

  const auto exists = invoke(registry, "exists", read_arguments);
  CHECK(exists.response.body == "true");

  const auto metadata = invoke(registry, "metadata", read_arguments);
  CHECK(metadata.response.ok);
  CHECK(metadata.response.body.find("\"isFile\":true") != std::string::npos);

  const auto listing = invoke(registry, "read_dir", payload([&](JsonWriter& writer) {
                                writer.key("path").string(forward_slashes(directory));
                              }));
  CHECK(listing.response.ok);
  CHECK(listing.response.body.find("hello.txt") != std::string::npos);

  const auto removed = invoke(registry, "remove", read_arguments);
  CHECK(removed.response.ok);
  CHECK_FALSE(std::filesystem::exists(file));

  std::filesystem::remove_all(directory);
}

TEST_CASE("fs plugin reports missing files as errors") {
  tauri::plugins::FsPlugin plugin;
  const CommandRegistry registry = plugin.commands();
  const auto missing = invoke(registry, "read_text_file", payload([](JsonWriter& writer) {
                                writer.key("path").string("this-file-does-not-exist.txt");
                              }));
  REQUIRE(missing.handled);
  CHECK_FALSE(missing.response.ok);
  CHECK(missing.response.body.find("cannot open the file") != std::string::npos);
}

TEST_CASE("fs plugin creates and lists nested directories") {
  const auto directory = make_temp_directory();
  tauri::plugins::FsPlugin plugin;
  const CommandRegistry registry = plugin.commands();
  const auto nested = directory / "a" / "b";
  const auto created = invoke(registry, "mkdir", payload([&](JsonWriter& writer) {
                                writer.key("path").string(forward_slashes(nested));
                                writer.key("recursive").boolean(true);
                              }));
  CHECK(created.response.ok);
  CHECK(std::filesystem::is_directory(nested));
  std::filesystem::remove_all(directory);
}

TEST_CASE("fs plugin canonicalizes paths") {
  const auto directory = make_temp_directory();
  tauri::plugins::FsPlugin plugin;
  const CommandRegistry registry = plugin.commands();
  const auto canonical = invoke(registry, "canonicalize", payload([&](JsonWriter& writer) {
                                  writer.key("path").string(forward_slashes(directory));
                                }));
  CHECK(canonical.response.ok);
  CHECK(canonical.response.body.find("tauri-cpp-plugin-test") != std::string::npos);
  std::filesystem::remove_all(directory);
}
