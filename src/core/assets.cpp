// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Embedded assets and MIME handling.

#include "tauri/assets.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>

namespace tauri {
namespace {

bool has_suffix(std::string_view value, std::string_view suffix) {
  return value.size() >= suffix.size() &&
         value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string normalize(std::string_view path) {
  std::string result(path);
  std::replace(result.begin(), result.end(), '\\', '/');
  while (!result.empty() && result.front() == '/') result.erase(0, 1);
  return result;
}

}  // namespace

std::string percent_decode(std::string_view input) {
  std::string output;
  output.reserve(input.size());
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (input[i] == '%' && i + 2 < input.size()) {
      const auto hex_value = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      const int high = hex_value(input[i + 1]);
      const int low = hex_value(input[i + 2]);
      if (high >= 0 && low >= 0) {
        output.push_back(static_cast<char>((high << 4) | low));
        i += 2;
        continue;
      }
    }
    output.push_back(input[i]);
  }
  return output;
}

std::string_view mime_type_for_path(std::string_view path) {
  auto dot = path.find_last_of('.');
  if (dot == std::string_view::npos) return "application/octet-stream";
  std::string extension(path.substr(dot));
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  static const std::pair<std::string_view, std::string_view> kTypes[] = {
      {".html", "text/html; charset=utf-8"},
      {".htm", "text/html; charset=utf-8"},
      {".js", "text/javascript; charset=utf-8"},
      {".mjs", "text/javascript; charset=utf-8"},
      {".css", "text/css; charset=utf-8"},
      {".json", "application/json"},
      {".map", "application/json"},
      {".svg", "image/svg+xml"},
      {".png", "image/png"},
      {".jpg", "image/jpeg"},
      {".jpeg", "image/jpeg"},
      {".gif", "image/gif"},
      {".webp", "image/webp"},
      {".ico", "image/x-icon"},
      {".woff", "font/woff"},
      {".woff2", "font/woff2"},
      {".ttf", "font/ttf"},
      {".otf", "font/otf"},
      {".wasm", "application/wasm"},
      {".txt", "text/plain; charset=utf-8"},
      {".xml", "application/xml"},
      {".pdf", "application/pdf"},
      {".mp4", "video/mp4"},
      {".webm", "video/webm"},
      {".mp3", "audio/mpeg"},
      {".wav", "audio/wav"},
  };
  for (const auto& [suffix, mime] : kTypes) {
    if (has_suffix(extension, suffix)) return mime;
  }
  return "application/octet-stream";
}

AssetResolver AssetResolver::from_table(const std::unordered_map<std::string, std::string>* table,
                                        std::string base_url) {
  AssetResolver resolver;
  resolver.table_ = table;
  resolver.base_url_ = std::move(base_url);
  return resolver;
}

Result<AssetResolver> AssetResolver::from_directory(const std::filesystem::path& directory) {
  std::error_code error;
  if (!std::filesystem::is_directory(directory, error)) {
    return unexpected(Error::io("asset directory does not exist: " + directory.string()));
  }
  AssetResolver resolver;
  resolver.directory_ = directory;
  return resolver;
}

std::optional<Asset> AssetResolver::get(std::string_view path) const {
  std::string normalized = normalize(path);
  if (normalized.empty()) normalized = "index.html";
  // Reject path traversal.
  if (normalized.find("..") != std::string::npos) return std::nullopt;

  if (table_ != nullptr) {
    auto it = table_->find(normalized);
    if (it == table_->end()) return std::nullopt;
    return Asset{it->second, mime_type_for_path(normalized)};
  }

  if (directory_) {
    const std::filesystem::path target = *directory_ / normalized;
    std::error_code error;
    if (!std::filesystem::is_regular_file(target, error)) return std::nullopt;
    std::ifstream input(target, std::ios::binary);
    if (!input) return std::nullopt;
    std::string content((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    auto it = mime_cache_.emplace(normalized, std::move(content)).first;
    return Asset{it->second, mime_type_for_path(normalized)};
  }

  return std::nullopt;
}

std::size_t AssetResolver::size() const noexcept { return table_ != nullptr ? table_->size() : 0; }

}  // namespace tauri
