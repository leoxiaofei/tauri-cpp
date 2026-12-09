// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Webview handle implementation.

#include "tauri/webview.hpp"

#include <spdlog/spdlog.h>

#include <utility>

#include "core/internal.hpp"
#include "runtime.hpp"
#include "tauri/app.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"

namespace tauri {

std::string WebviewUrl::to_string(std::string_view asset_origin, bool use_https) const {
  switch (kind_) {
    case Kind::External: return value_;
    case Kind::CustomProtocol:
      return "https://" + value_ + ".localhost/" +
             (custom_path_.empty() ? std::string() : custom_path_);
    case Kind::App: {
      std::string origin(asset_origin);
      if (!use_https && origin.rfind("https://", 0) == 0) {
        origin.replace(0, 8, "http://");
      }
      std::string path = value_;
      if (!path.empty() && path.front() == '/') path.erase(0, 1);
      while (!path.empty() && path.front() == '/') path.erase(0, 1);
      return origin + path;
    }
  }
  return value_;
}

bool Webview::is_valid() const noexcept {
  return impl_ && impl_->webview && impl_->webview->is_ready();
}

std::string Webview::label() const { return impl_ ? impl_->label : std::string(); }

void Webview::eval(std::string_view js) const {
  if (!impl_) return;
  async_runtime::run_on_main_thread(
      [impl = impl_, script = std::string(js)] { impl->eval(script); });
}

void Webview::navigate(std::string_view url) const {
  if (!impl_) return;
  async_runtime::run_on_main_thread([impl = impl_, target = std::string(url)] {
    if (impl->webview) impl->webview->navigate(target);
  });
}

void Webview::navigate_app(std::string_view path) const {
  if (!impl_ || !impl_->app) return;
  std::string target = impl_->app->assets.base_url();
  if (!path.empty() && path.front() == '/') path.remove_prefix(1);
  target.append(path);
  navigate(target);
}

void Webview::navigate_to_string(std::string_view html) const {
  if (!impl_) return;
  async_runtime::run_on_main_thread([impl = impl_, document = std::string(html)] {
    if (impl->webview) impl->webview->navigate_to_string(document);
  });
}

std::string Webview::url() const {
  if (!impl_) return {};
  if (impl_->webview && impl_->webview->is_ready()) return impl_->webview->url();
  return impl_->current_url;
}

void Webview::open_devtools() const {
  if (!impl_) return;
  async_runtime::run_on_main_thread([impl = impl_] {
    if (impl->webview) impl->webview->open_devtools();
  });
}

void Webview::close_devtools() const {
  if (!impl_) return;
  async_runtime::run_on_main_thread([impl = impl_] {
    if (impl->webview) impl->webview->close_devtools();
  });
}

void Webview::set_zoom(double scale) const {
  if (!impl_) return;
  impl_->zoom_factor = scale;
  async_runtime::run_on_main_thread([impl = impl_, scale] {
    if (impl->webview) impl->webview->set_zoom(scale);
  });
}

double Webview::zoom() const {
  if (!impl_) return 1.0;
  return impl_->webview ? impl_->webview->zoom() : impl_->zoom_factor;
}

void Webview::set_visible(bool visible) const {
  if (!impl_) return;
  impl_->is_visible = visible;
  async_runtime::run_on_main_thread([impl = impl_, visible] {
    if (impl->webview) impl->webview->set_visible(visible);
  });
}

void Webview::print() const {
  if (!impl_) return;
  async_runtime::run_on_main_thread([impl = impl_] {
    if (impl->webview) impl->webview->print();
  });
}

void Webview::clear_browsing_data() const {
  if (!impl_) return;
  async_runtime::run_on_main_thread([impl = impl_] {
    if (impl->webview) impl->webview->clear_browsing_data();
  });
}

Window Webview::window() const { return Window(impl_); }

AppHandle Webview::app_handle() const {
  return impl_ && impl_->app ? AppHandle(impl_->app) : AppHandle{};
}

}  // namespace tauri
