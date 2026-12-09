// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Tray icon handle.

#include <spdlog/spdlog.h>

#include "tauri/tray.hpp"

#include <algorithm>
#include <memory>
#include <utility>

#include "core/internal.hpp"
#include "runtime.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"

namespace tauri {
namespace {

void run_on_main(std::function<void()> task) { async_runtime::run_on_main_thread(std::move(task)); }

void log_ui_result(const char* action, const Result<void>& result) {
  if (!result) logger()->warn("failed to {}: {}", action, result.error().message());
}

}  // namespace

void TrayIcon::show() const {
  if (!core_ || id_.empty()) return;
  auto id = id_;
  run_on_main([id]() { log_ui_result("show the tray icon", detail::set_tray_visible(id, true)); });
}

void TrayIcon::hide() const {
  if (!core_ || id_.empty()) return;
  auto id = id_;
  run_on_main([id]() { log_ui_result("hide the tray icon", detail::set_tray_visible(id, false)); });
}

bool TrayIcon::is_visible() const {
  if (!core_ || id_.empty()) return false;
  return detail::tray_is_visible(id_);
}

void TrayIcon::set_tooltip(std::string_view tooltip) const {
  if (!core_ || id_.empty()) return;
  auto id = id_;
  auto text = std::string(tooltip);
  run_on_main([id, text = std::move(text)]() {
    log_ui_result("set the tray tooltip", detail::set_tray_tooltip(id, text));
  });
}

void TrayIcon::set_menu(Menu menu) const {
  if (!core_ || id_.empty()) return;
  for (auto& options : core_->tray_options) {
    if (options.id == id_) {
      options.menu = menu;
      break;
    }
  }
  auto core = core_;
  auto id = id_;
  run_on_main([core, id, menu = std::move(menu)]() mutable {
    std::weak_ptr<detail::AppCore> weak = core;
    auto result = detail::set_tray_menu(id, menu, [weak](const std::string& menu_id) {
      if (auto locked = weak.lock()) locked->handle_menu_click(menu_id);
    });
    if (!result) {
      logger()->warn("failed to update tray menu `{}`: {}", id, result.error().message());
    }
  });
}

void TrayIcon::set_icon(std::string_view icon) const {
  if (!core_ || id_.empty()) return;
  auto id = id_;
  auto path = std::string(icon);
  run_on_main([id, path = std::move(path)]() {
    log_ui_result("set the tray icon", detail::set_tray_icon(id, path));
  });
}

}  // namespace tauri
