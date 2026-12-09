// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Capabilities / ACL implementation.

#include "tauri/capabilities.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "tauri/config.hpp"
#include "tauri/path.hpp"

namespace tauri {
namespace {

std::string to_lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  return text;
}

std::vector<std::string> string_array(const JsonRef& value, std::string_view key) {
  std::vector<std::string> result;
  const JsonRef list = value.get(key);
  if (!list.is_array()) return result;
  for (JsonRef item : list.elements()) {
    if (item.is_string()) result.emplace_back(item.str());
  }
  return result;
}

Result<std::vector<std::string>> parse_scope_paths(const JsonRef& value, std::string_view key) {
  std::vector<std::string> result;
  const JsonRef list = value.get(key);
  if (!list.valid()) return result;
  if (!list.is_array()) {
    return unexpected(
        Error::invalid_args("capability scope `" + std::string(key) + "` must be an array"));
  }
  for (JsonRef entry : list.elements()) {
    if (entry.is_string()) {
      result.emplace_back(entry.str());
      continue;
    }
    if (entry.is_object()) {
      const JsonRef path = entry.get("path");
      if (path.is_string()) {
        result.emplace_back(path.str());
        continue;
      }
    }
    return unexpected(
        Error::invalid_args("capability scope entries must be strings or "
                            "{ \"path\": \"...\" } objects"));
  }
  return result;
}

struct CommandId {
  bool plugin = false;
  std::string plugin_name;
  std::string command;
};

CommandId parse_command(std::string_view command) {
  CommandId id;
  constexpr std::string_view kPrefix = "plugin:";
  if (command.rfind(kPrefix, 0) != 0) {
    id.command = std::string(command);
    return id;
  }
  const std::size_t bar = command.find('|', kPrefix.size());
  if (bar == std::string_view::npos) {
    id.command = std::string(command);
    return id;
  }
  id.plugin = true;
  id.plugin_name = std::string(command.substr(kPrefix.size(), bar - kPrefix.size()));
  id.command = std::string(command.substr(bar + 1));
  return id;
}

std::string normalize_name(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (char character : name) {
    if (character == 45 || character == 95) continue;
    out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
  }
  return out;
}

bool is_core_module(std::string_view module) {
  static const char* kModules[] = {"app",  "window", "webview", "event",
                                   "path", "menu",   "tray",    "resources"};
  for (const char* candidate : kModules) {
    if (module == candidate) return true;
  }
  return false;
}

bool contains(std::initializer_list<std::string_view> values, std::string_view needle) {
  for (const auto value : values) {
    if (normalize_name(value) == normalize_name(needle)) return true;
  }
  return false;
}

/// `core:default` (and `core:<module>:default`) only grants read-only / user
/// initiated commands, matching Tauri's safe default subsets.
bool is_core_default_command(std::string_view module, std::string_view command) {
  if (module == "app") {
    return contains({"version", "name", "identifier", "tauri_version"}, command);
  }
  if (module == "event") {
    return contains({"listen", "unlisten", "emit", "emit_to"}, command);
  }
  if (module == "window") {
    return contains({"title", "inner_size", "outer_position", "scale_factor", "theme",
                     "is_visible", "is_resizable", "is_decorated", "is_always_on_top",
                     "is_fullscreen", "is_maximized", "is_minimized", "has_menu", "all",
                     "start_dragging"},
                    command);
  }
  if (module == "webview") return command == "url";
  if (module == "path") return command == "resolve";
  return false;
}

/// `fs:default` grants read-only commands, always constrained by the built-in
/// app-data scope (see allows_path below).
bool is_fs_default_command(std::string_view command) {
  return contains({"read_text_file", "read_binary_file", "exists", "metadata", "read_dir",
                   "canonicalize"},
                  command);
}

/// Does `permission` (an identifier) grant command `id`?
bool permission_grants(std::string_view permission, const CommandId& id) {
  if (permission == "*") return true;
  if (!id.plugin) return true;  // application commands are allowed by default
  if (permission == "core:default") return is_core_default_command(id.plugin_name, id.command);

  const std::size_t colon = permission.find(':');
  if (colon == std::string_view::npos) return false;
  const std::string_view module = permission.substr(0, colon);
  const std::string_view rest = permission.substr(colon + 1);
  if (module == "core") {
    const std::size_t second = rest.find(':');
    if (second == std::string_view::npos) return false;
    const std::string_view core_module = rest.substr(0, second);
    const std::string_view permission_name = rest.substr(second + 1);
    if (core_module != id.plugin_name) return false;
    if (!is_core_module(core_module)) return false;
    if (permission_name == "default") return is_core_default_command(core_module, id.command);
    if (permission_name.rfind("allow-", 0) == 0) {
      return normalize_name(permission_name.substr(6)) == normalize_name(id.command);
    }
    return false;
  }

  if (module != id.plugin_name) return false;
  if (rest == "default") {
    if (module == "fs") return is_fs_default_command(id.command);
    return true;
  }
  if (rest.rfind("allow-", 0) == 0) {
    return normalize_name(rest.substr(6)) == normalize_name(id.command);
  }
  return false;
}

bool capability_grants(const Capability& capability, const CommandId& id) {
  for (const auto& permission : capability.permissions) {
    if (permission_grants(permission, id)) return true;
  }
  for (const auto& scoped : capability.scoped) {
    if (permission_grants(scoped.identifier, id)) return true;
  }
  return false;
}

std::string normalize_pattern(std::string pattern) {
  std::replace(pattern.begin(), pattern.end(), '\\', '/');
  std::string result;
  result.reserve(pattern.size());
  bool previous_slash = false;
  for (char character : pattern) {
    if (character == '/') {
      if (previous_slash) continue;
      previous_slash = true;
    } else {
      previous_slash = false;
    }
    result.push_back(character);
  }
  while (result.size() > 1 && result.back() == '/') result.pop_back();
  return result;
}

bool glob_match(const char* pattern, const char* text) {
  while (*pattern != '\0') {
    if (pattern[0] == '*' && pattern[1] == '*') {
      const char* rest = pattern + 2;
      if (*rest == '/') {
        // `**/` may match zero directories.
        if (glob_match(rest + 1, text)) return true;
      }
      for (const char* candidate = text;; ++candidate) {
        if (glob_match(rest, candidate)) return true;
        if (*candidate == '\0') break;
      }
      return false;
    }
    if (pattern[0] == '*') {
      for (const char* candidate = text;; ++candidate) {
        if (glob_match(pattern + 1, candidate)) return true;
        if (*candidate == '\0' || *candidate == '/') break;
      }
      return false;
    }
    if (pattern[0] == '?') {
      if (*text == '\0' || *text == '/') return false;
      ++pattern;
      ++text;
      continue;
    }
    if (*pattern != *text) return false;
    ++pattern;
    ++text;
  }
  return *text == '\0';
}

std::string expand_pattern(std::string_view pattern, const path::PathResolver& resolver) {
  std::string_view variable;
  std::string_view rest;
  if (!pattern.empty() && pattern.front() == '$') {
    const std::size_t slash = pattern.find('/');
    variable =
        pattern.substr(1, slash == std::string_view::npos ? std::string_view::npos : slash - 1);
    rest = slash == std::string_view::npos ? std::string_view{} : pattern.substr(slash);
  }

  std::filesystem::path base;
  const std::string name = to_lower(std::string(variable));
  if (name == "appconfig") {
    base = resolver.app_config_dir();
  } else if (name == "appdata") {
    base = resolver.app_data_dir();
  } else if (name == "applocaldata") {
    base = resolver.app_local_data_dir();
  } else if (name == "appcache") {
    base = resolver.app_cache_dir();
  } else if (name == "applog") {
    base = resolver.app_log_dir();
  } else if (name == "resource") {
    base = resolver.resource_dir();
  } else if (name == "exe") {
    base = resolver.executable_dir();
  } else if (name == "home") {
    base = resolver.home_dir();
  } else if (name == "temp") {
    base = resolver.temp_dir();
  } else if (name == "desktop") {
    base = resolver.desktop_dir();
  } else if (name == "document") {
    base = resolver.document_dir();
  } else if (name == "current") {
    std::error_code error;
    base = std::filesystem::current_path(error);
  } else {
    // Unknown variables are kept literally: they will simply never match an
    // absolute path, which fails closed.
    return normalize_pattern(std::string(pattern));
  }

  std::string combined = base.generic_string();
  if (!rest.empty()) combined += std::string(rest);
  return normalize_pattern(combined);
}

std::string normalize_path(const std::filesystem::path& path) {
  std::string text = path.lexically_normal().generic_string();
  std::string result;
  result.reserve(text.size());
  bool previous_slash = false;
  for (char character : text) {
    if (character == '/') {
      if (previous_slash) continue;
      previous_slash = true;
    } else {
      previous_slash = false;
    }
    result.push_back(character);
  }
  while (result.size() > 1 && result.back() == '/') result.pop_back();
  return result;
}

/// Tauri-like built-in scope applied to `fs:default` (read-only access to app
/// owned directories and bundled resources).
const PathScope& default_fs_scope() {
  static const PathScope scope = [] {
    PathScope result;
    result.allow = {"$APPDATA",  "$APPDATA/**",  "$APPLOCALDATA", "$APPLOCALDATA/**",
                    "$APPCACHE", "$APPCACHE/**", "$APPLOG",       "$APPLOG/**",
                    "$RESOURCE", "$RESOURCE/**"};
    return result;
  }();
  return scope;
}

bool scope_matches(const PathScope& scope, const std::filesystem::path& path,
                   const path::PathResolver& resolver) {
  std::string normalized = normalize_path(path);
#if defined(_WIN32)
  const std::string lowered_path = to_lower(normalized);
#else
  const std::string& lowered_path = normalized;
#endif
  for (const auto& denied : scope.deny) {
    const std::string pattern = expand_pattern(denied, resolver);
#if defined(_WIN32)
    if (glob_match(to_lower(pattern).c_str(), lowered_path.c_str())) return false;
#else
    if (glob_match(pattern.c_str(), lowered_path.c_str())) return false;
#endif
  }
  if (scope.allow.empty()) return false;
  for (const auto& allowed : scope.allow) {
    const std::string pattern = expand_pattern(allowed, resolver);
#if defined(_WIN32)
    if (glob_match(to_lower(pattern).c_str(), lowered_path.c_str())) return true;
#else
    if (glob_match(pattern.c_str(), lowered_path.c_str())) return true;
#endif
  }
  return false;
}

}  // namespace

Result<Capability> Capability::from_json(const JsonRef& value) {
  if (!value.is_object()) {
    return unexpected(Error::invalid_args("capability must be a JSON object"));
  }
  Capability capability;
  capability.identifier = json_string_or(value, "identifier", "");
  if (capability.identifier.empty()) {
    return unexpected(Error::invalid_args("capability is missing `identifier`"));
  }
  capability.description = json_string_or(value, "description", "");
  capability.windows = string_array(value, "windows");
  if (capability.windows.empty()) capability.windows.push_back("*");
  capability.platforms = string_array(value, "platforms");

  const JsonRef permissions = value.get("permissions");
  if (permissions.valid()) {
    if (!permissions.is_array()) {
      return unexpected(Error::invalid_args("capability `" + capability.identifier +
                                            "` has a non-array `permissions` field"));
    }
    for (JsonRef entry : permissions.elements()) {
      if (entry.is_string()) {
        capability.permissions.emplace_back(entry.str());
        continue;
      }
      if (!entry.is_object()) {
        return unexpected(
            Error::invalid_args("capability permissions must be strings or scoped objects"));
      }
      ScopedPermission scoped;
      scoped.identifier = json_string_or(entry, "identifier", "");
      if (scoped.identifier.empty()) {
        return unexpected(
            Error::invalid_args("scoped capability permission is missing `identifier`"));
      }
      auto allow = parse_scope_paths(entry, "allow");
      if (!allow) return unexpected(allow.error());
      auto deny = parse_scope_paths(entry, "deny");
      if (!deny) return unexpected(deny.error());
      scoped.scope.allow = std::move(*allow);
      scoped.scope.deny = std::move(*deny);
      if (scoped.scope.empty()) {
        capability.permissions.emplace_back(scoped.identifier);
      } else {
        capability.scoped.push_back(std::move(scoped));
      }
    }
  }
  return capability;
}

bool Capability::applies_to_window(std::string_view window) const {
  for (const auto& label : windows) {
    if (label == "*" || label == window) return true;
  }
  return false;
}

CapabilitySet CapabilitySet::from_config(const Config& config) {
  CapabilitySet set;
  set.capabilities_ = config.app.capability_defs;
  set.active_ = !set.capabilities_.empty() || !config.app.capability_refs.empty();
  return set;
}

bool CapabilitySet::allows(std::string_view command, std::string_view window) const {
  if (!active_) return true;
  const CommandId id = parse_command(command);
  if (!id.plugin) return true;  // app commands are not gated by capabilities
  for (const auto& capability : capabilities_) {
    if (!capability.applies_to_window(window)) continue;
    if (capability_grants(capability, id)) return true;
  }
  return false;
}

std::optional<bool> CapabilitySet::allows_path(std::string_view command, std::string_view window,
                                               const std::filesystem::path& path,
                                               const path::PathResolver& resolver) const {
  if (!active_) return std::nullopt;
  const CommandId id = parse_command(command);
  if (!id.plugin || id.plugin_name != "fs") return std::nullopt;

  bool saw_scope = false;
  bool allowed = false;
  for (const auto& capability : capabilities_) {
    if (!capability.applies_to_window(window)) continue;
    for (const auto& permission : capability.permissions) {
      if (!permission_grants(permission, id)) continue;
      if (permission == "fs:default") {
        // Explicitly opted into the built-in read-only scope.
        saw_scope = true;
        if (scope_matches(default_fs_scope(), path, resolver)) allowed = true;
        continue;
      }
      // Any other unscoped grant (e.g. `fs:allow-read-text-file` or `*`) is
      // intentionally unrestricted.
      return std::nullopt;
    }
    for (const auto& scoped : capability.scoped) {
      if (!permission_grants(scoped.identifier, id)) continue;
      saw_scope = true;
      if (scope_matches(scoped.scope, path, resolver)) allowed = true;
    }
  }
  if (!saw_scope) return std::nullopt;
  return allowed;
}

bool scope_pattern_matches(std::string_view pattern, std::string_view path) {
  const std::string normalized_pattern = normalize_pattern(std::string(pattern));
  const std::string normalized_path = normalize_pattern(std::string(path));
  return glob_match(normalized_pattern.c_str(), normalized_path.c_str());
}

}  // namespace tauri
