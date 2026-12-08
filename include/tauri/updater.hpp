// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Updater, mirroring `tauri-plugin-updater`.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tauri/config.hpp"
#include "tauri/error.hpp"
#include "tauri/json.hpp"

namespace tauri {

class AppHandle;

/// Platform identifier used in the update manifest (`windows-x86_64`,
/// `darwin-aarch64`, `linux-x86_64`, ...).
[[nodiscard]] std::string updater_target();

/// Current architecture (`x86_64`, `aarch64`, ...).
[[nodiscard]] std::string updater_arch();

/// Current operating system (`windows`, `macos`, `linux`).
[[nodiscard]] std::string updater_os();

/// Compares two version strings (`1.2.0` < `1.10.0`). Returns < 0, 0 or > 0.
int compare_versions(std::string_view left, std::string_view right);

/// The `plugins.updater` configuration.
struct UpdaterConfig {
  std::vector<std::string> endpoints;
  std::string pubkey;
  std::string current_version = "0.0.0";
  std::string target = updater_target();
  std::string arch = updater_arch();
  std::string os = updater_os();
  bool disabled = false;

  /// Parses a `plugins.updater` object. Endpoints may contain `{{target}}`,
  /// `{{arch}}`, `{{os}}` and `{{current_version}}` placeholders.
  static Result<UpdaterConfig> from_json(const JsonRef& plugin, std::string current_version);
};

/// Reads the updater configuration of the running application (application
/// version from `tauri.conf.json`).
UpdaterConfig updater_config_from_app(const AppHandle& app);

/// Information about an available update, parsed from `latest.json`.
struct UpdateInfo {
  std::string version;
  std::string notes;
  std::string pub_date;
  std::string url;
  std::string signature;
  std::string target;

  [[nodiscard]] bool valid() const noexcept { return !version.empty() && !url.empty(); }
};

/// Checks a manifest endpoint and downloads/verifies/launches an update.
class Updater {
 public:
  explicit Updater(UpdaterConfig config) : config_(std::move(config)) {}

  [[nodiscard]] const UpdaterConfig& config() const noexcept { return config_; }

  /// Queries the configured endpoints. Returns `nullopt` when the application
  /// is current, or the newest matching update.
  Result<std::optional<UpdateInfo>> check();

  /// Downloads the update artifact, verifies its minisign signature and
  /// returns the local path.
  Result<std::filesystem::path> download_and_verify(const UpdateInfo& info,
                                                    const std::filesystem::path& directory = {});

  /// Runs `check()` and, when an update exists, downloads, verifies and
  /// launches the platform installer. Returns the installed version, or an
  /// empty string when no update was available.
  Result<std::string> download_and_install();

 private:
  UpdaterConfig config_;
};

}  // namespace tauri
