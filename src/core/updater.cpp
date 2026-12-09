// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Updater core: manifest parsing, version comparison, download + minisign
// verification and installer launch.

#include "tauri/updater.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/minisign.hpp"
#include "runtime.hpp"
#include "tauri/app.hpp"
#include "tauri/log.hpp"

namespace tauri {
namespace {

std::string replace_all(std::string text, std::string_view needle, const std::string& value) {
  if (needle.empty()) return text;
  std::size_t position = 0;
  while ((position = text.find(needle, position)) != std::string::npos) {
    text.replace(position, needle.size(), value);
    position += value.size();
  }
  return text;
}

std::string substitute_endpoint(const std::string& endpoint, const UpdaterConfig& config) {
  std::string url = endpoint;
  url = replace_all(std::move(url), "{{target}}", config.target);
  url = replace_all(std::move(url), "{{arch}}", config.arch);
  url = replace_all(std::move(url), "{{os}}", config.os);
  url = replace_all(std::move(url), "{{current_version}}", config.current_version);
  return url;
}

std::string sanitize_file_name(std::string_view name) {
  std::string sanitized;
  sanitized.reserve(name.size());
  for (char character : name) {
    const bool allowed = std::isalnum(static_cast<unsigned char>(character)) || character == '.' ||
                         character == '-' || character == '_';
    sanitized.push_back(allowed ? character : '_');
  }
  return sanitized;
}

std::string url_file_name(const std::string& url) {
  std::size_t end = url.find_last_of("?#");
  std::string path = end == std::string::npos ? url : url.substr(0, end);
  const std::size_t slash = path.find_last_of("/\\");
  std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  return sanitize_file_name(name);
}

std::vector<std::uint64_t> numeric_parts(std::string_view version) {
  std::vector<std::uint64_t> parts;
  std::uint64_t current = 0;
  bool has_digits = false;
  for (char character : version) {
    if (character >= '0' && character <= '9') {
      current = current * 10 + static_cast<std::uint64_t>(character - '0');
      has_digits = true;
    } else {
      if (has_digits) {
        parts.push_back(current);
        current = 0;
        has_digits = false;
      }
    }
  }
  if (has_digits) parts.push_back(current);
  return parts;
}

}  // namespace

std::string updater_target() {
#if defined(_WIN32)
#if defined(_M_ARM64)
  return "windows-aarch64";
#else
  return "windows-x86_64";
#endif
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
  return "darwin-aarch64";
#else
  return "darwin-x86_64";
#endif
#else
#if defined(__aarch64__) || defined(__arm64__)
  return "linux-aarch64";
#else
  return "linux-x86_64";
#endif
#endif
}

std::string updater_arch() {
#if defined(_M_ARM64) || defined(__aarch64__) || defined(__arm64__)
  return "aarch64";
#else
  return "x86_64";
#endif
}

std::string updater_os() {
#if defined(_WIN32)
  return "windows";
#elif defined(__APPLE__)
  return "macos";
#else
  return "linux";
#endif
}

int compare_versions(std::string_view left, std::string_view right) {
  const auto split_prerelease = [](std::string_view version) {
    const std::size_t dash = version.find('-');
    if (dash == std::string_view::npos)
      return std::pair<std::string_view, std::string_view>{version, std::string_view{}};
    return std::pair<std::string_view, std::string_view>{version.substr(0, dash),
                                                         version.substr(dash + 1)};
  };
  const auto [left_main, left_pre] = split_prerelease(left);
  const auto [right_main, right_pre] = split_prerelease(right);

  auto left_parts = numeric_parts(left_main);
  auto right_parts = numeric_parts(right_main);
  const std::size_t count = std::max(left_parts.size(), right_parts.size());
  left_parts.resize(count, 0);
  right_parts.resize(count, 0);
  for (std::size_t index = 0; index < count; ++index) {
    if (left_parts[index] != right_parts[index]) {
      return left_parts[index] < right_parts[index] ? -1 : 1;
    }
  }
  if (left_pre.empty() && right_pre.empty()) return 0;
  if (left_pre.empty()) return 1;
  if (right_pre.empty()) return -1;
  const int comparison = left_pre.compare(right_pre);
  return comparison < 0 ? -1 : (comparison > 0 ? 1 : 0);
}

Result<UpdaterConfig> UpdaterConfig::from_json(const JsonRef& plugin, std::string current_version) {
  if (!plugin.is_object()) {
    return unexpected(Error::invalid_args("missing `plugins.updater` configuration"));
  }
  UpdaterConfig config;
  config.current_version = std::move(current_version);
  if (auto endpoints = plugin.get("endpoints"); endpoints.is_array()) {
    for (JsonRef endpoint : endpoints.elements()) {
      if (endpoint.is_string()) config.endpoints.emplace_back(endpoint.str());
    }
  }
  config.pubkey = json_string_or(plugin, "pubkey", "");
  config.disabled = json_bool_or(plugin, "disabled", false);
  if (auto target = plugin.get("target"); target.is_string()) config.target = target.str();
  if (auto arch = plugin.get("arch"); arch.is_string()) config.arch = arch.str();
  if (auto os = plugin.get("os"); os.is_string()) config.os = os.str();
  return config;
}

UpdaterConfig updater_config_from_app(const AppHandle& app) {
  const Config& application = app.config();
  UpdaterConfig config;
  config.current_version = application.version;
  const JsonRef plugin = application.plugins().get("updater");
  auto parsed = UpdaterConfig::from_json(plugin, application.version);
  if (parsed) return *parsed;
  return config;
}

Result<std::optional<UpdateInfo>> Updater::check() {
  if (config_.disabled) return std::optional<UpdateInfo>{};
  if (config_.endpoints.empty()) {
    return unexpected(Error::invalid_args("the updater has no endpoints configured"));
  }

  std::string last_error;
  bool any_response = false;
  for (const auto& endpoint : config_.endpoints) {
    const std::string url = substitute_endpoint(endpoint, config_);
    auto body = detail::http_get_text(url);
    if (!body) {
      last_error = body.error().message();
      continue;
    }
    auto document = Json::parse(*body);
    if (!document) {
      last_error = document.error().message();
      continue;
    }
    const JsonRef root = document->ref();
    if (!root.is_object()) {
      last_error = "update manifest is not a JSON object";
      continue;
    }
    any_response = true;

    UpdateInfo info;
    info.version = json_string_or(root, "version", "");
    info.notes = json_string_or(root, "notes", "");
    info.pub_date = json_string_or(root, "pub_date", "");
    if (info.version.empty()) {
      last_error = "update manifest has no `version`";
      continue;
    }
    if (compare_versions(info.version, config_.current_version) <= 0) {
      continue;  // this endpoint reports no newer version
    }

    const JsonRef platforms = root.get("platforms");
    if (platforms.is_object()) {
      auto entry = platforms.get(config_.target);
      if (!entry.is_object()) {
        last_error = "update manifest has no entry for `" + config_.target + "`";
        continue;
      }
      info.url = json_string_or(entry, "url", "");
      info.signature = json_string_or(entry, "signature", "");
      info.target = config_.target;
    } else {
      info.url = json_string_or(root, "url", "");
      info.signature = json_string_or(root, "signature", "");
      info.target = config_.target;
    }
    if (!info.valid()) {
      last_error = "update manifest entry is missing `url`";
      continue;
    }
    logger()->info("update available: {} (current {})", info.version, config_.current_version);
    return std::optional<UpdateInfo>(std::move(info));
  }

  if (any_response) return std::optional<UpdateInfo>{};
  return unexpected(Error::io(last_error.empty() ? "no update endpoint responded" : last_error));
}

Result<std::filesystem::path> Updater::download_and_verify(const UpdateInfo& info,
                                                           const std::filesystem::path& directory) {
  if (!info.valid()) {
    return unexpected(Error::invalid_args("invalid update information"));
  }
  if (config_.pubkey.empty()) {
    return unexpected(Error::invalid_args("the updater has no public key configured"));
  }

  std::filesystem::path target_directory = directory;
  if (target_directory.empty()) {
    std::error_code error;
    target_directory = std::filesystem::temp_directory_path(error) / "tauri-cpp-updater";
    if (error) target_directory = std::filesystem::current_path() / "tauri-cpp-updater";
  }
  std::error_code error;
  std::filesystem::create_directories(target_directory, error);

  std::string file_name = url_file_name(info.url);
  if (file_name.empty()) {
    const std::string version = sanitize_file_name(info.version);
    file_name = version.empty() ? "update.bin" : "update-" + version + ".bin";
  }
  const std::filesystem::path destination = target_directory / file_name;

  auto downloaded = detail::http_download(info.url, destination);
  if (!downloaded) return unexpected(downloaded.error());

  std::ifstream input(destination, std::ios::binary);
  if (!input) {
    return unexpected(Error::io("cannot read the downloaded update"));
  }
  const std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
  input.close();

  auto verified = detail::verify_minisign(bytes, info.signature, config_.pubkey);
  if (!verified) {
    std::filesystem::remove(destination);
    return unexpected(
        Error::io("update signature verification failed: " + verified.error().message()));
  }
  logger()->info("verified update {} ({} bytes)", info.version, bytes.size());
  return destination;
}

Result<std::string> Updater::download_and_install() {
  auto available = check();
  if (!available) return unexpected(available.error());
  if (!available->has_value()) return std::string();
  const UpdateInfo& info = **available;

  auto package = download_and_verify(info);
  if (!package) return unexpected(package.error());

  auto installed = detail::install_update_package(*package);
  if (!installed) return unexpected(installed.error());
  return info.version;
}

}  // namespace tauri
