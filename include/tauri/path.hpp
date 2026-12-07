// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Path resolution, mirroring `tauri::path::PathResolver`.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "tauri/error.hpp"

namespace tauri::path {

using PathBuf = std::filesystem::path;

/// Directories Tauri exposes through the `path` API.
enum class BaseDirectory {
  Audio,
  Cache,
  Config,
  Data,
  LocalData,
  Document,
  Download,
  Picture,
  Public,
  Video,
  Resource,
  Temp,
  AppConfig,
  AppData,
  AppLocalData,
  AppCache,
  AppLog,
  Desktop,
  Executable,
  Runtime,
  Home,
};

/// Resolves application paths (mirrors `tauri::path::PathResolver`).
class PathResolver {
 public:
  PathResolver(std::string app_name = {}, std::string app_version = {},
               std::filesystem::path resource_dir = {});

  /// Resolves a known base directory.
  Result<PathBuf> base(BaseDirectory directory) const;

  /// Resolves an arbitrary path against a base directory.
  Result<PathBuf> resolve(std::string_view path, BaseDirectory directory) const;

  [[nodiscard]] PathBuf app_config_dir() const;
  [[nodiscard]] PathBuf app_data_dir() const;
  [[nodiscard]] PathBuf app_local_data_dir() const;
  [[nodiscard]] PathBuf app_cache_dir() const;
  [[nodiscard]] PathBuf app_log_dir() const;
  [[nodiscard]] PathBuf resource_dir() const;
  [[nodiscard]] PathBuf executable_dir() const;
  [[nodiscard]] PathBuf home_dir() const;
  [[nodiscard]] PathBuf temp_dir() const;
  [[nodiscard]] PathBuf desktop_dir() const;
  [[nodiscard]] PathBuf document_dir() const;

  [[nodiscard]] const std::string& app_name() const noexcept { return app_name_; }

 private:
  std::string app_name_;
  std::string app_version_;
  std::filesystem::path resource_dir_;
};

/// Well-known folder from the Windows shell (`FOLDERID_*`).
Result<PathBuf> known_folder(std::string_view folder_id);

}  // namespace tauri::path
