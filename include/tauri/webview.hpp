// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Webview handles and URLs, mirroring `tauri::Webview` / `tauri::WebviewUrl`.
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "tauri/error.hpp"
#include "tauri/event.hpp"

namespace tauri {

class Window;
class AppHandle;
namespace detail {
struct WebviewCore;
class AppCore;
}  // namespace detail

/// Where a webview points, mirroring `tauri::WebviewUrl`.
class WebviewUrl {
 public:
  enum class Kind { App, External, CustomProtocol };

  WebviewUrl() = default;

  /// An app-relative path served by the asset protocol (`index.html`).
  static WebviewUrl app(std::string path) {
    WebviewUrl result;
    result.kind_ = Kind::App;
    result.value_ = std::move(path);
    return result;
  }

  /// An absolute `http(s)://` URL.
  static WebviewUrl external(std::string url) {
    WebviewUrl result;
    result.kind_ = Kind::External;
    result.value_ = std::move(url);
    return result;
  }

  /// A custom protocol registered with
  /// `Builder::register_uri_scheme_protocol`.
  static WebviewUrl custom_protocol(std::string scheme, std::string path) {
    WebviewUrl result;
    result.kind_ = Kind::CustomProtocol;
    result.value_ = std::move(scheme);
    result.custom_path_ = std::move(path);
    return result;
  }

  [[nodiscard]] Kind kind() const noexcept { return kind_; }
  [[nodiscard]] const std::string& value() const noexcept { return value_; }
  [[nodiscard]] const std::string& custom_path() const noexcept { return custom_path_; }

  /// Converts to the URL string used for navigation.
  [[nodiscard]] std::string to_string(std::string_view asset_origin = "https://tauri.localhost/",
                                      bool use_https = true) const;

 private:
  Kind kind_ = Kind::App;
  std::string value_;
  std::string custom_path_;
};

/// Payload delivered to page load handlers.
class PageLoadPayload {
 public:
  enum class Event { Started, Finished };

  PageLoadPayload(std::string url, Event event) : url_(std::move(url)), event_(event) {}

  [[nodiscard]] const std::string& url() const noexcept { return url_; }
  [[nodiscard]] Event event() const noexcept { return event_; }

 private:
  std::string url_;
  Event event_;
};

/// A webview handle, mirroring `tauri::Webview`.
class Webview {
 public:
  Webview() = default;

  [[nodiscard]] bool is_valid() const noexcept;
  [[nodiscard]] std::string label() const;

  /// Evaluates JavaScript in the webview.
  void eval(std::string_view js) const;

  /// Navigates to an absolute URL.
  void navigate(std::string_view url) const;
  /// Navigates to an app URL (asset protocol).
  void navigate_app(std::string_view path) const;

  /// Loads HTML from a string.
  void navigate_to_string(std::string_view html) const;

  /// The current URL (empty until the first navigation completes).
  [[nodiscard]] std::string url() const;

  void open_devtools() const;
  void close_devtools() const;
  void set_zoom(double scale) const;
  [[nodiscard]] double zoom() const;
  void set_visible(bool visible) const;
  void print() const;
  void clear_browsing_data() const;

  [[nodiscard]] Window window() const;
  [[nodiscard]] AppHandle app_handle() const;

  explicit Webview(std::shared_ptr<detail::WebviewCore> impl) : impl_(std::move(impl)) {}
  [[nodiscard]] const std::shared_ptr<detail::WebviewCore>& impl() const noexcept { return impl_; }

 private:
  std::shared_ptr<detail::WebviewCore> impl_;
};

}  // namespace tauri
