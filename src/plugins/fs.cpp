// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `fs` plugin.

#include "tauri/plugins/fs.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>
#include <vector>

#include "util.hpp"

namespace {

struct FsEntry {
  std::string name;
  std::string path;
  bool is_file = false;
  bool is_directory = false;
  std::uint64_t size = 0;
};

struct FsMetadata {
  std::uint64_t size = 0;
  bool is_file = false;
  bool is_directory = false;
  bool is_symlink = false;
  double modified = 0.0;
};

}  // namespace

TAURI_JSON_CODEC(FsEntry, (name, name), (path, path), (isFile, is_file),
                 (isDirectory, is_directory), (size, size));
TAURI_JSON_CODEC(FsMetadata, (size, size), (isFile, is_file), (isDirectory, is_directory),
                 (isSymlink, is_symlink), (modified, modified));

namespace tauri::plugins {
namespace {

using detail::path_to_utf8;
using detail::resolve_path;

std::string io_error(std::string_view action, const std::filesystem::path& path,
                     const std::string& message) {
  return std::string(action) + " failed for `" + path_to_utf8(path) + "`: " + message;
}

std::string read_text_file(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  std::ifstream input(path, std::ios::binary);
  if (!input) throw Error::io(io_error("read_text_file", path, "cannot open the file"));
  std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  return contents;
}

void write_text_file(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  const auto contents = args.require("contents");
  if (!contents.is_string()) throw Error::invalid_args("`contents` must be a string");
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) throw Error::io(io_error("write_text_file", path, "cannot open the file"));
  output.write(contents.str().data(), static_cast<std::streamsize>(contents.str().size()));
  if (!output) throw Error::io(io_error("write_text_file", path, "write failed"));
}

std::vector<std::uint8_t> read_binary_file(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  std::ifstream input(path, std::ios::binary);
  if (!input) throw Error::io(io_error("read_binary_file", path, "cannot open the file"));
  std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(input)),
                                 std::istreambuf_iterator<char>());
  return data;
}

void write_binary_file(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  auto contents = from_json<std::vector<std::uint8_t>>(args.require("contents"));
  if (!contents) throw contents.error();
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) throw Error::io(io_error("write_binary_file", path, "cannot open the file"));
  output.write(reinterpret_cast<const char*>(contents->data()),
               static_cast<std::streamsize>(contents->size()));
  if (!output) throw Error::io(io_error("write_binary_file", path, "write failed"));
}

bool exists(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  std::error_code error;
  return std::filesystem::exists(path, error);
}

void mkdir(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  const bool recursive = json_bool_or(args, "recursive", true);
  std::error_code error;
  if (recursive) {
    std::filesystem::create_directories(path, error);
  } else {
    std::filesystem::create_directory(path, error);
  }
  if (error) throw Error::io(io_error("mkdir", path, error.message()));
}

void remove(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  const bool recursive = json_bool_or(args, "recursive", false);
  std::error_code error;
  if (recursive) {
    std::filesystem::remove_all(path, error);
  } else {
    std::filesystem::remove(path, error);
  }
  if (error) throw Error::io(io_error("remove", path, error.message()));
}

std::vector<FsEntry> read_dir(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  std::error_code error;
  if (!std::filesystem::is_directory(path, error)) {
    throw Error::io(io_error("read_dir", path, "not a directory"));
  }
  std::vector<FsEntry> entries;
  for (const auto& entry : std::filesystem::directory_iterator(path, error)) {
    if (error) break;
    FsEntry item;
    item.name = path_to_utf8(entry.path().filename());
    item.path = path_to_utf8(entry.path());
    std::error_code type_error;
    item.is_directory = entry.is_directory(type_error);
    item.is_file = entry.is_regular_file(type_error);
    if (item.is_file) {
      std::error_code size_error;
      item.size = entry.file_size(size_error);
      if (size_error) item.size = 0;
    }
    entries.push_back(std::move(item));
  }
  std::sort(entries.begin(), entries.end(),
            [](const FsEntry& left, const FsEntry& right) { return left.name < right.name; });
  return entries;
}

void rename(CommandContext& context, const JsonRef& args) {
  const auto from = resolve_path(context, args, "from");
  const auto to = resolve_path(context, args, "to");
  std::error_code error;
  std::filesystem::rename(from, to, error);
  if (error) throw Error::io(io_error("rename", from, error.message()));
}

void copy(CommandContext& context, const JsonRef& args) {
  const auto from = resolve_path(context, args, "from");
  const auto to = resolve_path(context, args, "to");
  std::error_code error;
  std::filesystem::copy(from, to,
                        json_bool_or(args, "recursive", true)
                            ? std::filesystem::copy_options::recursive |
                                  std::filesystem::copy_options::overwrite_existing
                            : std::filesystem::copy_options::overwrite_existing,
                        error);
  if (error) throw Error::io(io_error("copy", from, error.message()));
}

FsMetadata metadata(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  std::error_code error;
  const auto link_status = std::filesystem::symlink_status(path, error);
  if (error) throw Error::io(io_error("metadata", path, error.message()));
  std::error_code target_error;
  const auto status = std::filesystem::status(path, target_error);
  FsMetadata result;
  result.is_symlink = std::filesystem::is_symlink(link_status);
  result.is_directory = std::filesystem::is_directory(status);
  result.is_file = std::filesystem::is_regular_file(status);
  if (result.is_file) {
    std::error_code size_error;
    result.size = std::filesystem::file_size(path, size_error);
    if (size_error) result.size = 0;
  }
  std::error_code time_error;
  const auto modified = std::filesystem::last_write_time(path, time_error);
  if (!time_error) {
    const auto system_time = std::chrono::system_clock::now() +
                             (modified - std::filesystem::file_time_type::clock::now());
    result.modified = static_cast<double>(
        std::chrono::duration_cast<std::chrono::milliseconds>(system_time.time_since_epoch())
            .count());
  }
  return result;
}

std::string canonicalize(CommandContext& context, const JsonRef& args) {
  const auto path = resolve_path(context, args);
  std::error_code error;
  const auto canonical = std::filesystem::canonical(path, error);
  if (error) throw Error::io(io_error("canonicalize", path, error.message()));
  return path_to_utf8(canonical);
}

}  // namespace

CommandRegistry FsPlugin::commands() {
  CommandRegistry registry;
  register_command<read_text_file>(registry, "read_text_file");
  register_command<write_text_file>(registry, "write_text_file");
  register_command<read_binary_file>(registry, "read_binary_file");
  register_command<write_binary_file>(registry, "write_binary_file");
  register_command<exists>(registry, "exists");
  register_command<mkdir>(registry, "mkdir");
  register_command<remove>(registry, "remove");
  register_command<read_dir>(registry, "read_dir");
  register_command<rename>(registry, "rename");
  register_command<copy>(registry, "copy");
  register_command<metadata>(registry, "metadata");
  register_command<canonicalize>(registry, "canonicalize");
  return registry;
}

}  // namespace tauri::plugins
