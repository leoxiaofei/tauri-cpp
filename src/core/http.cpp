// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// HTTP helper used by the updater: `file://` is served locally so tests and
// offline environments work; everything else goes to the platform stack.

#include "runtime.hpp"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace tauri::detail {
namespace {

bool is_file_url(const std::string& url) { return url.rfind("file://", 0) == 0; }

std::filesystem::path path_from_file_url(std::string url) {
  url.erase(0, 7);  // file://
#if defined(_WIN32)
  if (!url.empty() && url.front() == '/') url.erase(0, 1);
#endif
  return std::filesystem::path(url);
}

Result<std::string> read_all(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) return unexpected(Error::io("cannot open `" + path.string() + "`"));
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

}  // namespace

Result<HttpResponse> http_get(const std::string& url, const std::vector<std::string>& headers) {
  if (is_file_url(url)) {
    auto body = read_all(path_from_file_url(url));
    if (!body) return unexpected(body.error());
    HttpResponse response;
    response.status = 200;
    response.body = std::move(*body);
    return response;
  }
  return platform_http_get(url, headers);
}

Result<std::string> http_get_text(const std::string& url, const std::vector<std::string>& headers) {
  auto response = http_get(url, headers);
  if (!response) return unexpected(response.error());
  if (response->status < 200 || response->status >= 300) {
    return unexpected(Error::io("HTTP " + std::to_string(response->status) + " for `" + url + "`"));
  }
  return std::move(response->body);
}

Result<void> http_download(const std::string& url, const std::filesystem::path& destination) {
  if (is_file_url(url)) {
    auto source = path_from_file_url(url);
    std::error_code error;
    std::filesystem::copy_file(source, destination,
                               std::filesystem::copy_options::overwrite_existing, error);
    if (error) {
      return unexpected(Error::io("cannot copy `" + source.string() + "`: " + error.message()));
    }
    return {};
  }
  return platform_http_download(url, destination);
}

}  // namespace tauri::detail
