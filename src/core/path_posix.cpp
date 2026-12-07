// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Path resolution for macOS and Linux (XDG base directories).

#include "tauri/path.hpp"

#include <cstdlib>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace tauri::path {
namespace {

std::filesystem::path home() {
  if (const char* value = std::getenv("HOME"); value != nullptr && *value != '\0') {
    return std::filesystem::path(value);
  }
  return std::filesystem::current_path();
}

std::filesystem::path env_or(const char* name, const std::filesystem::path& fallback) {
  if (const char* value = std::getenv(name); value != nullptr && *value != '\0') {
    return std::filesystem::path(value);
  }
  return fallback;
}

std::filesystem::path config_home() { return env_or("XDG_CONFIG_HOME", home() / ".config"); }

std::filesystem::path data_home() { return env_or("XDG_DATA_HOME", home() / ".local" / "share"); }

std::filesystem::path cache_home() { return env_or("XDG_CACHE_HOME", home() / ".cache"); }

/// Reads a `XDG_*_DIR` entry from `user-dirs.dirs` on Linux.
std::filesystem::path xdg_user_dir(const char* variable, const char* fallback_name) {
#if defined(__APPLE__)
  (void)variable;
  return home() / fallback_name;
#else
  const auto file = config_home() / "user-dirs.dirs";
  std::error_code error;
  if (std::filesystem::is_regular_file(file, error)) {
    std::ifstream input(file);
    std::string line;
    const std::string prefix = std::string(variable) + "=";
    while (std::getline(input, line)) {
      if (line.rfind(prefix, 0) != 0) continue;
      std::string value = line.substr(prefix.size());
      if (!value.empty() && value.front() == '"') value.erase(0, 1);
      if (!value.empty() && value.back() == '"') value.pop_back();
      const std::string home_token = "$HOME";
      if (value.rfind(home_token, 0) == 0) {
        value = home().string() + value.substr(home_token.size());
      }
      return std::filesystem::path(value);
    }
  }
  return home() / fallback_name;
#endif
}

std::filesystem::path current_executable() {
#if defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> buffer(size + 1, '\0');
  if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
  std::error_code error;
  const auto resolved = std::filesystem::canonical(buffer.data(), error);
  if (error) return std::filesystem::path(buffer.data());
  return resolved;
#else
  std::error_code error;
  const auto executable = std::filesystem::canonical("/proc/self/exe", error);
  if (!error) return executable;
  return {};
#endif
}

std::filesystem::path executable_directory() {
  const auto executable = current_executable();
  if (!executable.empty() && executable.has_parent_path()) return executable.parent_path();
  return std::filesystem::current_path();
}

}  // namespace

Result<PathBuf> known_folder(std::string_view folder_id) {
  // Kept for API compatibility with the Windows backend; the names map to the
  // closest POSIX equivalents.
  if (folder_id == "roaming_app_data") return config_home();
  if (folder_id == "local_app_data") return data_home();
  if (folder_id == "desktop") return xdg_user_dir("XDG_DESKTOP_DIR", "Desktop");
  if (folder_id == "documents") return xdg_user_dir("XDG_DOCUMENTS_DIR", "Documents");
  if (folder_id == "downloads") return xdg_user_dir("XDG_DOWNLOAD_DIR", "Downloads");
  if (folder_id == "pictures") return xdg_user_dir("XDG_PICTURES_DIR", "Pictures");
  if (folder_id == "videos") return xdg_user_dir("XDG_VIDEOS_DIR", "Videos");
  if (folder_id == "music") return xdg_user_dir("XDG_MUSIC_DIR", "Music");
  if (folder_id == "public") return home() / "Public";
  if (folder_id == "profile") return home();
  return unexpected(Error::not_found("unknown folder id: " + std::string(folder_id)));
}

PathResolver::PathResolver(std::string app_name, std::string app_version,
                           std::filesystem::path resource_dir)
    : app_name_(std::move(app_name)),
      app_version_(std::move(app_version)),
      resource_dir_(std::move(resource_dir)) {}

PathBuf PathResolver::app_config_dir() const {
#if defined(__APPLE__)
  return home() / "Library" / "Application Support" / app_name_;
#else
  return config_home() / app_name_;
#endif
}

PathBuf PathResolver::app_data_dir() const { return app_config_dir(); }

PathBuf PathResolver::app_local_data_dir() const {
#if defined(__APPLE__)
  return home() / "Library" / "Application Support" / app_name_;
#else
  return data_home() / app_name_;
#endif
}

PathBuf PathResolver::app_cache_dir() const {
#if defined(__APPLE__)
  return home() / "Library" / "Caches" / app_name_;
#else
  return cache_home() / app_name_;
#endif
}

PathBuf PathResolver::app_log_dir() const {
#if defined(__APPLE__)
  return home() / "Library" / "Logs" / app_name_;
#else
  return data_home() / app_name_ / "logs";
#endif
}

PathBuf PathResolver::resource_dir() const {
  if (!resource_dir_.empty()) return resource_dir_;
#if defined(__APPLE__)
  // <bundle>.app/Contents/MacOS/<binary> -> <bundle>.app/Contents/Resources
  const auto executable = current_executable();
  if (!executable.empty()) {
    const auto macos = executable.parent_path();
    if (macos.filename() == "MacOS" && macos.parent_path().filename() == "Contents") {
      return macos.parent_path() / "Resources";
    }
    return macos;
  }
  return std::filesystem::current_path();
#else
  return executable_directory();
#endif
}

PathBuf PathResolver::executable_dir() const { return executable_directory(); }

PathBuf PathResolver::home_dir() const { return home(); }

PathBuf PathResolver::temp_dir() const {
  std::error_code error;
  auto path = std::filesystem::temp_directory_path(error);
  if (error) return "/tmp";
  return path;
}

PathBuf PathResolver::desktop_dir() const { return xdg_user_dir("XDG_DESKTOP_DIR", "Desktop"); }
PathBuf PathResolver::document_dir() const {
  return xdg_user_dir("XDG_DOCUMENTS_DIR", "Documents");
}

Result<PathBuf> PathResolver::base(BaseDirectory directory) const {
  switch (directory) {
    case BaseDirectory::Audio: return xdg_user_dir("XDG_MUSIC_DIR", "Music");
    case BaseDirectory::Cache: return cache_home();
    case BaseDirectory::Config: return config_home();
    case BaseDirectory::Data: return data_home();
    case BaseDirectory::LocalData: return data_home();
    case BaseDirectory::Document: return document_dir();
    case BaseDirectory::Download: return xdg_user_dir("XDG_DOWNLOAD_DIR", "Downloads");
    case BaseDirectory::Picture: return xdg_user_dir("XDG_PICTURES_DIR", "Pictures");
    case BaseDirectory::Public: return home() / "Public";
    case BaseDirectory::Video: return xdg_user_dir("XDG_VIDEOS_DIR", "Videos");
    case BaseDirectory::Resource: return resource_dir();
    case BaseDirectory::Temp: return temp_dir();
    case BaseDirectory::AppConfig: return app_config_dir();
    case BaseDirectory::AppData: return app_data_dir();
    case BaseDirectory::AppLocalData: return app_local_data_dir();
    case BaseDirectory::AppCache: return app_cache_dir();
    case BaseDirectory::AppLog: return app_log_dir();
    case BaseDirectory::Desktop: return desktop_dir();
    case BaseDirectory::Executable: return executable_directory();
    case BaseDirectory::Runtime: return resource_dir();
    case BaseDirectory::Home: return home_dir();
  }
  return unexpected(Error::unsupported("unsupported base directory"));
}

Result<PathBuf> PathResolver::resolve(std::string_view path, BaseDirectory directory) const {
  auto base_path = base(directory);
  if (!base_path) return unexpected(base_path.error());
  if (path.empty()) return *base_path;
  std::filesystem::path relative{std::string(path)};
  if (relative.is_absolute()) return relative;
  return *base_path / relative;
}

}  // namespace tauri::path
