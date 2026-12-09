// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "util.hpp"

#include "tauri/app.hpp"

#if defined(_WIN32)
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace tauri::plugins::detail {
namespace {

std::string to_lower(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return out;
}

}  // namespace

std::filesystem::path path_from_utf8(std::string_view text) {
#if defined(_WIN32)
  if (text.empty()) return {};
  const int size =
      MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring wide(static_cast<std::size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
  return std::filesystem::path(wide);
#else
  return std::filesystem::path(std::string(text));
#endif
}

std::string path_to_utf8(const std::filesystem::path& path) {
#if defined(_WIN32)
  const std::wstring wide = path.wstring();
  if (wide.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                       nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), size,
                      nullptr, nullptr);
  return out;
#else
  return path.string();
#endif
}

bool parse_base_directory(std::string_view name, path::BaseDirectory& out) {
  static const std::unordered_map<std::string_view, path::BaseDirectory> kDirectories = {
      {"Audio", path::BaseDirectory::Audio},
      {"Cache", path::BaseDirectory::Cache},
      {"Config", path::BaseDirectory::Config},
      {"Data", path::BaseDirectory::Data},
      {"LocalData", path::BaseDirectory::LocalData},
      {"Document", path::BaseDirectory::Document},
      {"Download", path::BaseDirectory::Download},
      {"Picture", path::BaseDirectory::Picture},
      {"Public", path::BaseDirectory::Public},
      {"Video", path::BaseDirectory::Video},
      {"Resource", path::BaseDirectory::Resource},
      {"Temp", path::BaseDirectory::Temp},
      {"AppConfig", path::BaseDirectory::AppConfig},
      {"AppData", path::BaseDirectory::AppData},
      {"AppLocalData", path::BaseDirectory::AppLocalData},
      {"AppCache", path::BaseDirectory::AppCache},
      {"AppLog", path::BaseDirectory::AppLog},
      {"Desktop", path::BaseDirectory::Desktop},
      {"Executable", path::BaseDirectory::Executable},
      {"Runtime", path::BaseDirectory::Runtime},
      {"Home", path::BaseDirectory::Home},
  };
  auto it = kDirectories.find(name);
  if (it == kDirectories.end()) {
    auto lower = to_lower(name);
    for (const auto& [key, value] : kDirectories) {
      if (to_lower(key) == lower) {
        out = value;
        return true;
      }
    }
    return false;
  }
  out = it->second;
  return true;
}

void enforce_path_scope(const CommandContext& context, const std::filesystem::path& path) {
  if (!context.path_allowed) return;
  if (!context.path_allowed(path)) {
    throw Error::permission("path `" + path_to_utf8(path) + "` is outside the allowed fs scope");
  }
}

std::filesystem::path resolve_path(const CommandContext& context, std::string_view value,
                                   std::string_view base_directory) {
  std::filesystem::path result;
  if (base_directory.empty()) {
    result = path_from_utf8(value);
    if (result.is_relative()) result = std::filesystem::absolute(result);
  } else {
    path::BaseDirectory directory;
    if (!parse_base_directory(base_directory, directory)) {
      throw Error::invalid_args("unknown base directory `" + std::string(base_directory) + "`");
    }
    if (context.app == nullptr) throw Error::runtime("AppHandle is not available");
    const auto resolver = context.app->path();
    auto resolved = resolver.resolve(value, directory);
    if (!resolved) throw resolved.error();
    result = *resolved;
  }
  // Collapse `..` before the capability check; otherwise a path like
  // `$TEMP/../../secret` would textually match a `$TEMP/**` allow rule.
  result = result.lexically_normal();
  enforce_path_scope(context, result);
  return result;
}

std::filesystem::path resolve_path(const CommandContext& context, const JsonRef& args,
                                   std::string_view key) {
  const JsonRef path = args.require(key);
  if (!path.is_string()) {
    throw Error::invalid_args("`" + std::string(key) + "` must be a string");
  }
  std::string base_directory;
  const JsonRef base = args.get("baseDir");
  if (base.is_string()) base_directory = std::string(base.str());
  return resolve_path(context, path.str(), base_directory);
}

}  // namespace tauri::plugins::detail
