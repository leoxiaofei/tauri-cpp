// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Capabilities / ACL: which commands a window may call, plus fs path scopes.
//
// This mirrors the Tauri v2 capability model:
//   app.security.capabilities: [ <capability object> | "<capability identifier>" ]
// A capability has `identifier`, optional `description`, `windows` (labels or
// "*"), optional `platforms`, and `permissions`. Permission entries are either
// identifiers (`core:window:default`, `fs:allow-read-text-file`, `fs:default`)
// or scoped objects:
//   { "identifier": "fs:allow-read-text-file",
//     "allow": [{ "path": "$APPDATA/**" }],
//     "deny": [{ "path": "$APPDATA/secret/**" }] }
#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tauri/error.hpp"
#include "tauri/json.hpp"

namespace tauri {

struct Config;
namespace path {
class PathResolver;
}  // namespace path

/// Path patterns attached to one permission entry.
struct PathScope {
  std::vector<std::string> allow;
  std::vector<std::string> deny;

  [[nodiscard]] bool empty() const noexcept { return allow.empty() && deny.empty(); }
};

/// A permission entry that carries a path scope.
struct ScopedPermission {
  std::string identifier;
  PathScope scope;
};

/// One capability definition.
struct Capability {
  std::string identifier;
  std::string description;
  std::vector<std::string> windows{"*"};
  std::vector<std::string> platforms;
  std::vector<std::string> permissions;
  std::vector<ScopedPermission> scoped;

  static Result<Capability> from_json(const JsonRef& value);
  [[nodiscard]] bool applies_to_window(std::string_view window) const;
};

/// The application's capability set. `active()` is false when no capabilities
/// are configured, in which case every command is allowed (backwards compatible
/// with applications that do not use the ACL).
class CapabilitySet {
 public:
  CapabilitySet() = default;

  /// Builds the set from a parsed configuration (inline capabilities and
  /// capabilities loaded from the `capabilities/` directory).
  static CapabilitySet from_config(const Config& config);

  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] const std::vector<Capability>& capabilities() const noexcept {
    return capabilities_;
  }

  /// Whether `window` may call `command` (e.g. `plugin:fs|read_text_file`).
  [[nodiscard]] bool allows(std::string_view command, std::string_view window) const;

  /// Path check for a command granted with scopes. Returns `nullopt` when the
  /// command is not granted with a path scope (no restriction), `true`/`false`
  /// when at least one matching grant carries an fs scope.
  [[nodiscard]] std::optional<bool> allows_path(std::string_view command, std::string_view window,
                                                const std::filesystem::path& path,
                                                const path::PathResolver& resolver) const;

 private:
  std::vector<Capability> capabilities_;
  bool active_ = false;
};

/// Glob matcher used by fs scopes: `*` (no separator), `**` (any), `?`.
/// Both arguments are compared as generic (`/`) strings.
[[nodiscard]] bool scope_pattern_matches(std::string_view pattern, std::string_view path);

}  // namespace tauri
