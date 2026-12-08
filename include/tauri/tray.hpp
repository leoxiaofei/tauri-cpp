// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// System tray icon, mirroring `tauri::tray::TrayIcon`.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "tauri/error.hpp"
#include "tauri/menu.hpp"

namespace tauri {

namespace detail {
class AppCore;
}

/// Options used to create a tray icon.
struct TrayIconOptions {
  std::string id = "main";
  std::string tooltip;
  /// Path to a PNG/ICO image. Empty uses the platform default application icon.
  std::string icon;
  /// Context menu shown on click/right click.
  Menu menu;
};

/// Event raised by a tray icon.
struct TrayIconEvent {
  enum class Kind { Click, DoubleClick, RightClick, Enter, Move, Leave };

  Kind kind = Kind::Click;
  double x = 0.0;
  double y = 0.0;
};

/// A tray icon handle. Cheap to copy; the icon lives until the app exits.
class TrayIcon {
 public:
  TrayIcon() = default;

  [[nodiscard]] const std::string& id() const noexcept { return id_; }
  [[nodiscard]] bool is_valid() const noexcept { return !id_.empty(); }

  void show() const;
  void hide() const;
  [[nodiscard]] bool is_visible() const;
  void set_tooltip(std::string_view tooltip) const;
  void set_menu(Menu menu) const;
  void set_icon(std::string_view icon) const;

 private:
  friend class AppHandle;

  TrayIcon(std::shared_ptr<detail::AppCore> core, std::string id)
      : core_(std::move(core)), id_(std::move(id)) {}

  std::shared_ptr<detail::AppCore> core_;
  std::string id_;
};

using TrayIconEventHandler = std::function<void(const TrayIconEvent&)>;

}  // namespace tauri
