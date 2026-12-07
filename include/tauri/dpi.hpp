// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// DPI-aware geometry types, mirroring `tauri::dpi`.
#pragma once

#include <cstdint>
#include <optional>

namespace tauri {

/// A position in physical pixels.
struct PhysicalPosition {
  std::int32_t x = 0;
  std::int32_t y = 0;

  bool operator==(const PhysicalPosition& other) const noexcept {
    return x == other.x && y == other.y;
  }
};

/// A position in logical (scale independent) pixels.
struct LogicalPosition {
  double x = 0.0;
  double y = 0.0;

  bool operator==(const LogicalPosition& other) const noexcept {
    return x == other.x && y == other.y;
  }
};

struct PhysicalSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  [[nodiscard]] double aspect_ratio() const noexcept {
    return height == 0 ? 0.0 : static_cast<double>(width) / static_cast<double>(height);
  }
  bool operator==(const PhysicalSize& other) const noexcept {
    return width == other.width && height == other.height;
  }
};

struct LogicalSize {
  double width = 0.0;
  double height = 0.0;

  [[nodiscard]] double aspect_ratio() const noexcept {
    return height == 0.0 ? 0.0 : width / height;
  }
  bool operator==(const LogicalSize& other) const noexcept {
    return width == other.width && height == other.height;
  }
};

/// A size that can be physical or logical, mirroring `tauri::Size`.
struct Size {
  enum class Kind { Physical, Logical };

  Kind kind = Kind::Physical;
  PhysicalSize physical{};
  LogicalSize logical{};

  static Size from_physical(PhysicalSize size) {
    Size out;
    out.kind = Kind::Physical;
    out.physical = size;
    return out;
  }
  static Size from_logical(LogicalSize size) {
    Size out;
    out.kind = Kind::Logical;
    out.logical = size;
    return out;
  }
};

/// A position that can be physical or logical, mirroring `tauri::Position`.
struct Position {
  enum class Kind { Physical, Logical };

  Kind kind = Kind::Physical;
  PhysicalPosition physical{};
  LogicalPosition logical{};

  static Position from_physical(PhysicalPosition position) {
    Position out;
    out.kind = Kind::Physical;
    out.physical = position;
    return out;
  }
  static Position from_logical(LogicalPosition position) {
    Position out;
    out.kind = Kind::Logical;
    out.logical = position;
    return out;
  }
};

/// System theme.
enum class Theme { Auto, Light, Dark };

/// DPI scaling information of a monitor.
struct ScaleFactor {
  double factor = 1.0;

  [[nodiscard]] PhysicalSize to_physical(LogicalSize size) const noexcept {
    return PhysicalSize{static_cast<std::uint32_t>(size.width * factor + 0.5),
                        static_cast<std::uint32_t>(size.height * factor + 0.5)};
  }
  [[nodiscard]] LogicalSize to_logical(PhysicalSize size) const noexcept {
    return LogicalSize{static_cast<double>(size.width) / factor,
                       static_cast<double>(size.height) / factor};
  }
  [[nodiscard]] PhysicalPosition to_physical(LogicalPosition position) const noexcept {
    return PhysicalPosition{static_cast<std::int32_t>(position.x * factor + 0.5),
                            static_cast<std::int32_t>(position.y * factor + 0.5)};
  }
  [[nodiscard]] LogicalPosition to_logical(PhysicalPosition position) const noexcept {
    return LogicalPosition{static_cast<double>(position.x) / factor,
                           static_cast<double>(position.y) / factor};
  }
};

/// A monitor attached to the system.
struct Monitor {
  std::string name;
  PhysicalSize size;
  PhysicalPosition position;
  ScaleFactor scale_factor;
};

/// A physical rectangle.
struct Rect {
  Position position;
  Size size;
};

}  // namespace tauri
