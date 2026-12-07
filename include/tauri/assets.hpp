// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Embedded asset resolver, mirroring `tauri::AssetResolver`.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "tauri/error.hpp"

namespace tauri {

/// Default origin of the asset protocol: a custom `https` host on Windows
/// (WebView2 intercepts `https://tauri.localhost/`), a real custom scheme on
/// macOS and Linux (`tauri://localhost/`).
#if defined(_WIN32)
inline constexpr const char* kDefaultAssetOrigin = "https://tauri.localhost/";
#else
inline constexpr const char* kDefaultAssetOrigin = "tauri://localhost/";
#endif

/// A resolved asset: immutable bytes plus the MIME type.
struct Asset {
  std::string_view bytes;
  std::string_view mime;
};

/// Resolves app-relative paths (`index.html`, `assets/app.js`) to assets.
///
/// Embedding is generated at build time by `tauri_asset_embed`
/// (see `tools/asset_embed.cpp`); `from_directory` serves from disk for
/// development.
class AssetResolver {
 public:
  AssetResolver() = default;

  /// Builds a resolver over an in-memory table (generated code).
  static AssetResolver from_table(const std::unordered_map<std::string, std::string>* table,
                                  std::string base_url = kDefaultAssetOrigin);

  /// Builds a resolver that serves files from `directory`.
  static Result<AssetResolver> from_directory(const std::filesystem::path& directory);

  /// Looks up an app-relative path (leading slashes are ignored, percent
  /// decoding is the caller's responsibility). The root path resolves to
  /// `index.html`.
  [[nodiscard]] std::optional<Asset> get(std::string_view path) const;

  /// The origin used by the custom protocol (`https://tauri.localhost/`).
  [[nodiscard]] const std::string& base_url() const noexcept { return base_url_; }
  [[nodiscard]] bool empty() const noexcept { return table_ == nullptr && !directory_; }

  /// Number of embedded assets (0 for directory based resolvers).
  [[nodiscard]] std::size_t size() const noexcept;

 private:
  const std::unordered_map<std::string, std::string>* table_ = nullptr;
  std::optional<std::filesystem::path> directory_;
  std::string base_url_ = kDefaultAssetOrigin;
  mutable std::unordered_map<std::string, std::string> mime_cache_;
};

/// Guesses a MIME type from a file extension.
[[nodiscard]] std::string_view mime_type_for_path(std::string_view path);

/// Percent-decodes a URL path. Returns an empty string on invalid input.
[[nodiscard]] std::string percent_decode(std::string_view input);

}  // namespace tauri
