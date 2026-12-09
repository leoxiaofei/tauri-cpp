// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Window handle implementation.

#include "tauri/window.hpp"

#include <climits>
#include <cmath>
#include <functional>
#include <utility>

#include "core/internal.hpp"
#include "runtime.hpp"
#include "tauri/app.hpp"
#include "tauri/async.hpp"

namespace tauri {
namespace {

/// Native window operations must run on the UI thread. Queries stay direct,
/// but every mutating call is marshalled and re-checks the window pointer on
/// the main thread in case it was destroyed while the task was queued.
int safe_int(double value) {
  if (!std::isfinite(value)) return 0;
  if (value >= static_cast<double>(INT_MAX)) return INT_MAX;
  if (value <= static_cast<double>(INT_MIN)) return INT_MIN;
  return static_cast<int>(value);
}

void schedule_window(const std::shared_ptr<detail::WebviewCore>& impl,
                     std::function<void(detail::WindowImpl&)> task) {
  if (!impl || !task) return;
  if (detail::EventLoop::instance().is_main_thread()) {
    if (impl->window) task(*impl->window);
    return;
  }
  async_runtime::run_on_main_thread([impl, task = std::move(task)]() {
    if (impl->window) task(*impl->window);
  });
}

}  // namespace

bool Window::is_valid() const noexcept {
  return impl_ && impl_->window && impl_->window->is_valid();
}

std::string Window::label() const { return impl_ ? impl_->label : std::string(); }

AppHandle Window::app_handle() const {
  return impl_ && impl_->app ? AppHandle(impl_->app) : AppHandle{};
}

void Window::set_title(std::string_view title) const {
  const std::string value(title);
  schedule_window(impl_, [value](detail::WindowImpl& window) { window.set_title(value); });
}

std::string Window::title() const { return is_valid() ? impl_->window->title() : std::string(); }

void Window::set_size(Size size) const {
  schedule_window(impl_, [size](detail::WindowImpl& window) {
    if (size.kind == Size::Kind::Physical) {
      window.set_size(safe_int(size.physical.width), safe_int(size.physical.height));
    } else {
      const double scale = window.scale_factor();
      window.set_size(safe_int(size.logical.width * scale), safe_int(size.logical.height * scale));
    }
  });
}

PhysicalSize Window::inner_size() const {
  return is_valid() ? impl_->window->inner_size() : PhysicalSize{};
}

PhysicalSize Window::outer_size() const {
  return is_valid() ? impl_->window->outer_size() : PhysicalSize{};
}

void Window::set_position(Position position) const {
  schedule_window(impl_, [position](detail::WindowImpl& window) {
    if (position.kind == Position::Kind::Physical) {
      window.set_position(position.physical.x, position.physical.y);
    } else {
      const double scale = window.scale_factor();
      window.set_position(safe_int(position.logical.x * scale),
                          safe_int(position.logical.y * scale));
    }
  });
}

PhysicalPosition Window::inner_position() const {
  return is_valid() ? impl_->window->inner_position() : PhysicalPosition{};
}

PhysicalPosition Window::outer_position() const {
  return is_valid() ? impl_->window->outer_position() : PhysicalPosition{};
}

void Window::set_resizable(bool resizable) const {
  schedule_window(impl_,
                  [resizable](detail::WindowImpl& window) { window.set_resizable(resizable); });
}
bool Window::is_resizable() const { return is_valid() && impl_->window->is_resizable(); }

void Window::set_decorations(bool decorations) const {
  schedule_window(
      impl_, [decorations](detail::WindowImpl& window) { window.set_decorations(decorations); });
}
bool Window::is_decorated() const { return is_valid() && impl_->window->is_decorated(); }

void Window::set_always_on_top(bool always_on_top) const {
  schedule_window(impl_, [always_on_top](detail::WindowImpl& window) {
    window.set_always_on_top(always_on_top);
  });
}
bool Window::is_always_on_top() const { return is_valid() && impl_->window->is_always_on_top(); }

void Window::set_fullscreen(bool fullscreen) const {
  schedule_window(impl_,
                  [fullscreen](detail::WindowImpl& window) { window.set_fullscreen(fullscreen); });
}
bool Window::is_fullscreen() const { return is_valid() && impl_->window->is_fullscreen(); }

void Window::set_maximized(bool maximized) const {
  schedule_window(impl_,
                  [maximized](detail::WindowImpl& window) { window.set_maximized(maximized); });
}
bool Window::is_maximized() const { return is_valid() && impl_->window->is_maximized(); }

void Window::set_minimized(bool minimized) const {
  schedule_window(impl_,
                  [minimized](detail::WindowImpl& window) { window.set_minimized(minimized); });
}
bool Window::is_minimized() const { return is_valid() && impl_->window->is_minimized(); }

void Window::set_visible(bool visible) const {
  schedule_window(impl_, [visible](detail::WindowImpl& window) { window.set_visible(visible); });
}
void Window::show() const { set_visible(true); }
void Window::hide() const { set_visible(false); }
bool Window::is_visible() const { return is_valid() && impl_->window->is_visible(); }

void Window::set_focus() const {
  schedule_window(impl_, [](detail::WindowImpl& window) { window.set_focus(); });
}

void Window::set_skip_taskbar(bool skip) const {
  schedule_window(impl_, [skip](detail::WindowImpl& window) { window.set_skip_taskbar(skip); });
}

void Window::set_theme(Theme theme) const {
  schedule_window(impl_, [theme](detail::WindowImpl& window) { window.set_theme(theme); });
}

Theme Window::theme() const { return is_valid() ? impl_->window->theme() : Theme::Auto; }

void Window::center() const {
  schedule_window(impl_, [](detail::WindowImpl& window) { window.center(); });
}

void Window::start_dragging() const {
  schedule_window(impl_, [](detail::WindowImpl& window) { window.start_dragging(); });
}

double Window::scale_factor() const { return is_valid() ? impl_->window->scale_factor() : 1.0; }

void Window::close() const {
  schedule_window(impl_, [](detail::WindowImpl& window) { window.request_close(); });
}

void Window::destroy() const {
  schedule_window(impl_, [](detail::WindowImpl& window) { window.force_destroy(); });
}

EventId Window::on_window_event(WindowEventHandler handler) const {
  if (!impl_ || !handler) return 0;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  const EventId id = impl_->next_handler_id++;
  impl_->extra_window_handlers.emplace(id, std::move(handler));
  return id;
}

Result<void> Window::set_menu(Menu menu) const {
  if (!impl_ || !impl_->window) {
    return unexpected(Error::window("invalid window"));
  }
  auto webview = impl_;
  Menu copy = menu;
  auto result = detail::set_window_menu(impl_->window->native_handle(), menu,
                                        [webview](const std::string& id) {
                                          if (webview->app)
                                            webview->app->handle_menu_click(id, webview->label);
                                        });
  if (!result) return result;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->window_menu = std::move(copy);
  impl_->has_window_menu = true;
  return {};
}

Result<void> Window::remove_menu() const {
  if (!impl_ || !impl_->window) {
    return unexpected(Error::window("invalid window"));
  }
  auto result = detail::remove_window_menu(impl_->window->native_handle());
  if (!result) return result;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->window_menu = Menu();
  impl_->has_window_menu = false;
  return {};
}

bool Window::has_menu() const {
  if (!impl_) return false;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->has_window_menu;
}

void Window::remove_window_event_listener(EventId id) const {
  if (!impl_) return;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->extra_window_handlers.erase(id);
}

void Window::emit_json(std::string_view event, std::string payload_json) const {
  if (impl_ && impl_->app) {
    impl_->app->emit_event(EmitArgs(std::string(event), std::move(payload_json)),
                           EventTarget::labeled(impl_->label));
  }
}

void Window::emit_to_json(const EventTarget& target, std::string_view event,
                          std::string payload_json) const {
  if (impl_ && impl_->app) {
    impl_->app->emit_event(EmitArgs(std::string(event), std::move(payload_json)), target);
  }
}

EventId Window::listen(std::string_view event, EventHandler handler) const {
  if (!impl_ || !impl_->app || !handler) return 0;
  return impl_->app->listeners.listen(std::string(event), std::move(handler),
                                      EventTarget::labeled(impl_->label));
}

EventId Window::once(std::string_view event, EventHandler handler) const {
  if (!impl_ || !impl_->app || !handler) return 0;
  return impl_->app->listeners.listen(std::string(event), std::move(handler),
                                      EventTarget::labeled(impl_->label), true);
}

void Window::unlisten(EventId id) const {
  if (impl_ && impl_->app) impl_->app->listeners.unlisten(id);
}

void* Window::native_handle() const {
  return is_valid() ? impl_->window->native_handle() : nullptr;
}

}  // namespace tauri
