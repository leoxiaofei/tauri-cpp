// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Path resolution for Windows.

#include "tauri/path.hpp"

#include <shlobj.h>
#include <windows.h>

#include <array>
#include <system_error>

#include "strings.hpp"

namespace tauri::path {
namespace {

std::filesystem::path known_folder_path(REFKNOWNFOLDERID folder) {
  PWSTR raw = nullptr;
  if (FAILED(SHGetKnownFolderPath(folder, KF_FLAG_CREATE, nullptr, &raw)) || raw == nullptr) {
    if (raw != nullptr) CoTaskMemFree(raw);
    return {};
  }
  std::filesystem::path result(raw);
  CoTaskMemFree(raw);
  return result;
}

std::filesystem::path executable_path() {
  std::array<wchar_t, MAX_PATH * 2> buffer{};
  const DWORD length =
      GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
  if (length == 0) return std::filesystem::current_path();
  return std::filesystem::path(std::wstring(buffer.data(), length));
}

std::filesystem::path known_folder_by_name(std::string_view name) {
  if (name == "roaming_app_data") return known_folder_path(FOLDERID_RoamingAppData);
  if (name == "local_app_data") return known_folder_path(FOLDERID_LocalAppData);
  if (name == "desktop") return known_folder_path(FOLDERID_Desktop);
  if (name == "documents") return known_folder_path(FOLDERID_Documents);
  if (name == "downloads") return known_folder_path(FOLDERID_Downloads);
  if (name == "pictures") return known_folder_path(FOLDERID_Pictures);
  if (name == "videos") return known_folder_path(FOLDERID_Videos);
  if (name == "music") return known_folder_path(FOLDERID_Music);
  if (name == "public") return known_folder_path(FOLDERID_Public);
  if (name == "profile") return known_folder_path(FOLDERID_Profile);
  return {};
}

}  // namespace

Result<PathBuf> known_folder(std::string_view folder_id) {
  auto path = known_folder_by_name(folder_id);
  if (path.empty()) {
    return unexpected(Error::not_found("unknown folder id: " + std::string(folder_id)));
  }
  return path;
}

PathResolver::PathResolver(std::string app_name, std::string app_version,
                           std::filesystem::path resource_dir)
    : app_name_(std::move(app_name)),
      app_version_(std::move(app_version)),
      resource_dir_(std::move(resource_dir)) {}

PathBuf PathResolver::app_config_dir() const {
  auto base = known_folder_path(FOLDERID_RoamingAppData);
  return base / std::filesystem::path(detail::utf8_to_wide(app_name_));
}

PathBuf PathResolver::app_data_dir() const { return app_config_dir(); }

PathBuf PathResolver::app_local_data_dir() const {
  auto base = known_folder_path(FOLDERID_LocalAppData);
  return base / std::filesystem::path(detail::utf8_to_wide(app_name_));
}

PathBuf PathResolver::app_cache_dir() const { return app_local_data_dir() / L"cache"; }

PathBuf PathResolver::app_log_dir() const { return app_local_data_dir() / L"logs"; }

PathBuf PathResolver::resource_dir() const {
  if (!resource_dir_.empty()) return resource_dir_;
  auto exe = executable_path();
  return exe.has_parent_path() ? exe.parent_path() : std::filesystem::current_path();
}

PathBuf PathResolver::executable_dir() const {
  auto exe = executable_path();
  return exe.has_parent_path() ? exe.parent_path() : std::filesystem::current_path();
}

PathBuf PathResolver::home_dir() const { return known_folder_path(FOLDERID_Profile); }

PathBuf PathResolver::temp_dir() const {
  std::array<wchar_t, MAX_PATH * 2> buffer{};
  const DWORD length = GetTempPathW(static_cast<DWORD>(buffer.size()), buffer.data());
  if (length == 0) return {};
  return std::filesystem::path(std::wstring(buffer.data(), length));
}

PathBuf PathResolver::desktop_dir() const { return known_folder_path(FOLDERID_Desktop); }
PathBuf PathResolver::document_dir() const { return known_folder_path(FOLDERID_Documents); }

Result<PathBuf> PathResolver::base(BaseDirectory directory) const {
  switch (directory) {
    case BaseDirectory::Audio: return known_folder_path(FOLDERID_Music);
    case BaseDirectory::Cache: return known_folder_path(FOLDERID_LocalAppData) / L"cache";
    case BaseDirectory::Config: return known_folder_path(FOLDERID_RoamingAppData);
    case BaseDirectory::Data: return known_folder_path(FOLDERID_RoamingAppData);
    case BaseDirectory::LocalData: return known_folder_path(FOLDERID_LocalAppData);
    case BaseDirectory::Document: return known_folder_path(FOLDERID_Documents);
    case BaseDirectory::Download: return known_folder_path(FOLDERID_Downloads);
    case BaseDirectory::Picture: return known_folder_path(FOLDERID_Pictures);
    case BaseDirectory::Public: return known_folder_path(FOLDERID_Public);
    case BaseDirectory::Video: return known_folder_path(FOLDERID_Videos);
    case BaseDirectory::Resource: return resource_dir();
    case BaseDirectory::Temp: return temp_dir();
    case BaseDirectory::AppConfig: return app_config_dir();
    case BaseDirectory::AppData: return app_data_dir();
    case BaseDirectory::AppLocalData: return app_local_data_dir();
    case BaseDirectory::AppCache: return app_cache_dir();
    case BaseDirectory::AppLog: return app_log_dir();
    case BaseDirectory::Desktop: return desktop_dir();
    case BaseDirectory::Executable: return executable_dir();
    case BaseDirectory::Runtime: return resource_dir();
    case BaseDirectory::Home: return home_dir();
  }
  return unexpected(Error::unsupported("unsupported base directory"));
}

Result<PathBuf> PathResolver::resolve(std::string_view path, BaseDirectory directory) const {
  auto base_path = base(directory);
  if (!base_path) return unexpected(base_path.error());
  if (path.empty()) return *base_path;
  std::filesystem::path relative(detail::utf8_to_wide(path));
  if (relative.is_absolute()) return relative;
  return *base_path / relative;
}

}  // namespace tauri::path
