// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// WebviewWindow builders and handles.

#include "tauri/webview_window.hpp"

#include <spdlog/spdlog.h>

#include <climits>
#include <cmath>
#include <filesystem>
#include <memory>
#include <utility>

#include "core/internal.hpp"
#include "runtime.hpp"
#include "tauri/log.hpp"

namespace tauri {
namespace {

int safe_int(double value) {
  if (!std::isfinite(value)) return 0;
  if (value >= static_cast<double>(INT_MAX)) return INT_MAX;
  if (value <= static_cast<double>(INT_MIN)) return INT_MIN;
  return static_cast<int>(value);
}

std::string metadata_script(const std::string& label) {
  const auto quote = [](const std::string& value) {
    JsonWriter writer;
    writer.string(value);
    return writer.dump();
  };
  std::string script =
      "(function(){var i=window.__TAURI_INTERNALS__;if(!i||!i.metadata)return;"
      "i.metadata.currentWindow.label=";
  script += quote(label);
  script += ";i.metadata.currentWebview.label=";
  script += quote(label);
  script += ";})();";
  return script;
}

}  // namespace

WebviewWindowBuilder::WebviewWindowBuilder(std::shared_ptr<detail::AppCore> core, std::string label,
                                           WebviewUrl url)
    : core_(std::move(core)), label_(std::move(label)), url_(std::move(url)) {}

WebviewWindowBuilder WebviewWindowBuilder::create(std::shared_ptr<detail::AppCore> core,
                                                  std::string label, WebviewUrl url) {
  return WebviewWindowBuilder(std::move(core), std::move(label), std::move(url));
}

WebviewWindowBuilder WebviewWindowBuilder::from_config(std::shared_ptr<detail::AppCore> core,
                                                       const WindowConfig& config) {
  WebviewUrl url = WebviewUrl::app(config.url.empty() ? "index.html" : config.url);
  if (config.url.rfind("http://", 0) == 0 || config.url.rfind("https://", 0) == 0) {
    url = WebviewUrl::external(config.url);
  }
  WebviewWindowBuilder builder(std::move(core), config.label, std::move(url));
  builder.title_ = config.title.empty() ? std::string() : config.title;
  builder.width_ = config.width;
  builder.height_ = config.height;
  builder.x_ = config.x;
  builder.y_ = config.y;
  builder.min_width_ = config.min_width;
  builder.min_height_ = config.min_height;
  builder.max_width_ = config.max_width;
  builder.max_height_ = config.max_height;
  builder.resizable_ = config.resizable;
  builder.decorations_ = config.decorations;
  builder.transparent_ = config.transparent;
  builder.always_on_top_ = config.always_on_top;
  builder.visible_ = config.visible;
  builder.center_ = config.center;
  builder.fullscreen_ = config.fullscreen;
  builder.maximized_ = config.maximized;
  builder.focused_ = config.focus;
  builder.skip_taskbar_ = config.skip_taskbar;
  builder.devtools_ = config.devtools;
  builder.zoom_hotkeys_ = config.zoom_hotkeys_enabled;
  builder.background_color_ = config.background_color;
  builder.additional_browser_args_ = config.additional_browser_args;
  if (config.theme == "dark") builder.theme_ = Theme::Dark;
  if (config.theme == "light") builder.theme_ = Theme::Light;
  return builder;
}

#define TAURI_WINDOW_BUILDER_FORWARD(name, field)    \
  WebviewWindowBuilder& WebviewWindowBuilder::name { \
    field;                                           \
    return *this;                                    \
  }

WebviewWindowBuilder& WebviewWindowBuilder::title(std::string title) {
  title_ = std::move(title);
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::inner_size(double width, double height) {
  width_ = width;
  height_ = height;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::min_inner_size(double width, double height) {
  min_width_ = width;
  min_height_ = height;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::max_inner_size(double width, double height) {
  max_width_ = width;
  max_height_ = height;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::position(double x, double y) {
  x_ = x;
  y_ = y;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::resizable(bool resizable) {
  resizable_ = resizable;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::decorations(bool decorations) {
  decorations_ = decorations;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::transparent(bool transparent) {
  transparent_ = transparent;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::always_on_top(bool always_on_top) {
  always_on_top_ = always_on_top;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::visible(bool visible) {
  visible_ = visible;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::center() {
  center_ = true;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::fullscreen(bool fullscreen) {
  fullscreen_ = fullscreen;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::maximized(bool maximized) {
  maximized_ = maximized;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::focused(bool focused) {
  focused_ = focused;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::skip_taskbar(bool skip) {
  skip_taskbar_ = skip;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::theme(Theme theme) {
  theme_ = theme;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::devtools(bool enabled) {
  devtools_ = enabled;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::initialization_script(std::string script) {
  initialization_scripts_.push_back(std::move(script));
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::user_agent(std::string user_agent) {
  user_agent_ = std::move(user_agent);
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::additional_browser_args(std::string args) {
  additional_browser_args_ = std::move(args);
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::background_color(std::string color) {
  background_color_ = std::move(color);
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::zoom_hotkeys_enabled(bool enabled) {
  zoom_hotkeys_ = enabled;
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::on_page_load(
    std::function<void(Webview, const PageLoadPayload&)> handler) {
  page_load_handler_ = std::move(handler);
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::on_navigation(
    std::function<bool(const std::string&)> handler) {
  navigation_handler_ = std::move(handler);
  return *this;
}
WebviewWindowBuilder& WebviewWindowBuilder::on_window_event(WindowEventHandler handler) {
  window_event_handler_ = std::move(handler);
  return *this;
}

Result<WebviewWindow> WebviewWindowBuilder::build() {
  if (!core_) {
    return unexpected(Error::runtime("the application core is no longer available"));
  }
  if (core_->get_webview(label_) != nullptr) {
    return unexpected(Error::window("a webview with label `" + label_ + "` already exists"));
  }

  auto webview_core = std::make_shared<detail::WebviewCore>();
  webview_core->app = core_;
  webview_core->label = label_;
  webview_core->devtools_enabled = devtools_;
  webview_core->page_load_handler = page_load_handler_;
  const bool use_https = core_->assets.base_url().rfind("https://", 0) == 0;
  const std::string initial_url = url_.to_string(core_->assets.base_url(), use_https);
  if (navigation_handler_) {
    webview_core->navigation_handler = navigation_handler_;
  } else {
    // Default to same policy as IPC: app assets, configured window URLs, dev
    // URL and registered custom schemes. Applications can still override this
    // with WebviewWindowBuilder::on_navigation.
    std::weak_ptr<detail::AppCore> weak_core = core_;
    webview_core->navigation_handler = [weak_core, initial_url](const std::string& url) {
      auto core = weak_core.lock();
      if (core == nullptr) return false;
      if (detail::is_same_origin(url, initial_url)) return true;
      return detail::is_trusted_ipc_origin(url, core->config, core->uri_scheme_protocols);
    };
  }
  webview_core->window_event_handler = window_event_handler_;
  webview_core->is_visible = visible_;

  detail::WindowOptions window_options;
  window_options.title = title_.empty() ? core_->config.product_name : title_;
  window_options.width = safe_int(width_);
  window_options.height = safe_int(height_);
  window_options.min_width = safe_int(min_width_.value_or(0));
  window_options.min_height = safe_int(min_height_.value_or(0));
  window_options.max_width = safe_int(max_width_.value_or(0));
  window_options.max_height = safe_int(max_height_.value_or(0));
  if (x_) window_options.x = safe_int(*x_);
  if (y_) window_options.y = safe_int(*y_);
  window_options.resizable = resizable_;
  window_options.decorations = decorations_;
  window_options.transparent = transparent_;
  window_options.always_on_top = always_on_top_;
  window_options.visible = visible_;
  window_options.center = center_;
  window_options.fullscreen = fullscreen_;
  window_options.maximized = maximized_;
  window_options.focused = focused_;
  window_options.skip_taskbar = skip_taskbar_;
  window_options.theme = theme_;
  window_options.devtools = devtools_;
  window_options.zoom_hotkeys = zoom_hotkeys_;

  detail::WebViewOptions web_options;
  web_options.app_identifier =
      core_->config.identifier.empty() ? core_->config.product_name : core_->config.identifier;
  web_options.devtools = devtools_;
  web_options.transparent = transparent_;
  web_options.zoom_hotkeys = zoom_hotkeys_;
  web_options.user_agent = user_agent_;
  web_options.additional_browser_args = additional_browser_args_;

  webview_core->window = std::make_unique<detail::WindowImpl>();
  auto created = webview_core->window->create(webview_core.get(), window_options);
  if (!created) {
    return unexpected(created.error());
  }

  webview_core->webview = std::make_unique<detail::WebViewHost>(webview_core.get());
  auto webview_created = webview_core->webview->create(webview_core->window.get(), web_options);
  if (!webview_created) {
    return unexpected(webview_created.error());
  }
  webview_core->window->set_webview(webview_core->webview.get());
  webview_core->window->set_webview_bounds();

  // Register before navigating so IPC from the first page finds the window.
  core_->register_webview(webview_core);

  // Initialization scripts run in insertion order.
  for (const auto& script : core_->initialization_scripts) {
    webview_core->webview->add_initialization_script(script);
  }
  webview_core->webview->add_initialization_script(metadata_script(label_));
  for (const auto& script : initialization_scripts_) {
    webview_core->webview->add_initialization_script(script);
  }
  webview_core->webview->flush_pending_scripts();

  if (webview_core->webview->is_ready()) {
    webview_core->current_url = initial_url;
    spdlog::debug("navigating [{}] to {}", label_, initial_url);
    webview_core->webview->navigate(initial_url);
  }

  return WebviewWindow(std::move(webview_core));
}

// ---------------------------------------------------------------------------
// WebviewWindow
// ---------------------------------------------------------------------------

Result<WebviewWindow> WebviewWindow::create(std::shared_ptr<detail::AppCore> core,
                                            std::string label, WebviewUrl url) {
  return WebviewWindowBuilder::create(std::move(core), std::move(label), std::move(url)).build();
}

WebviewWindowBuilder WebviewWindow::builder(std::shared_ptr<detail::AppCore> core,
                                            std::string label, WebviewUrl url) {
  return WebviewWindowBuilder::create(std::move(core), std::move(label), std::move(url));
}

bool WebviewWindow::is_valid() const noexcept { return impl_ && impl_->alive.load(); }
std::string WebviewWindow::label() const { return impl_ ? impl_->label : std::string(); }

Window WebviewWindow::window() const { return Window(impl_); }
Webview WebviewWindow::webview() const { return Webview(impl_); }

AppHandle WebviewWindow::app_handle() const {
  return impl_ && impl_->app ? AppHandle(impl_->app) : AppHandle{};
}

void WebviewWindow::eval(std::string_view js) const { webview().eval(js); }
void WebviewWindow::navigate(std::string_view url) const { webview().navigate(url); }
std::string WebviewWindow::url() const { return webview().url(); }
void WebviewWindow::open_devtools() const { webview().open_devtools(); }
void WebviewWindow::set_zoom(double scale) const { webview().set_zoom(scale); }

void WebviewWindow::set_title(std::string_view title) const { window().set_title(title); }
std::string WebviewWindow::title() const { return window().title(); }
void WebviewWindow::set_size(Size size) const { window().set_size(size); }
PhysicalSize WebviewWindow::inner_size() const { return window().inner_size(); }
void WebviewWindow::set_position(Position position) const { window().set_position(position); }
PhysicalPosition WebviewWindow::outer_position() const { return window().outer_position(); }
void WebviewWindow::set_resizable(bool resizable) const { window().set_resizable(resizable); }
bool WebviewWindow::is_resizable() const { return window().is_resizable(); }
void WebviewWindow::set_decorations(bool decorations) const {
  window().set_decorations(decorations);
}
void WebviewWindow::set_always_on_top(bool always_on_top) const {
  window().set_always_on_top(always_on_top);
}
void WebviewWindow::set_fullscreen(bool fullscreen) const { window().set_fullscreen(fullscreen); }
bool WebviewWindow::is_fullscreen() const { return window().is_fullscreen(); }
void WebviewWindow::set_maximized(bool maximized) const { window().set_maximized(maximized); }
bool WebviewWindow::is_maximized() const { return window().is_maximized(); }
void WebviewWindow::set_minimized(bool minimized) const { window().set_minimized(minimized); }
bool WebviewWindow::is_minimized() const { return window().is_minimized(); }
void WebviewWindow::set_visible(bool visible) const { window().set_visible(visible); }
void WebviewWindow::show() const { window().show(); }
void WebviewWindow::hide() const { window().hide(); }
bool WebviewWindow::is_visible() const { return window().is_visible(); }
void WebviewWindow::set_focus() const { window().set_focus(); }
void WebviewWindow::center() const { window().center(); }
void WebviewWindow::set_theme(Theme theme) const { window().set_theme(theme); }
void WebviewWindow::start_dragging() const { window().start_dragging(); }
double WebviewWindow::scale_factor() const { return window().scale_factor(); }
void WebviewWindow::close() const { window().close(); }
void WebviewWindow::destroy() const { window().destroy(); }
void* WebviewWindow::native_handle() const { return window().native_handle(); }

}  // namespace tauri
