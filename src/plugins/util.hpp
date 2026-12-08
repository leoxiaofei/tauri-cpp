// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Helpers shared by the built-in plugins (internal).
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "tauri/command.hpp"
#include "tauri/path.hpp"

namespace tauri::plugins::detail {

/// Converts UTF-8 text to a filesystem path (wide on Windows).
std::filesystem::path path_from_utf8(std::string_view text);

/// Converts a filesystem path to UTF-8 text.
std::string path_to_utf8(const std::filesystem::path& path);

/// Parses a Tauri base-directory name (`AppConfig`, `Temp`, `Home`, ...).
bool parse_base_directory(std::string_view name, path::BaseDirectory& out);

/// Resolves `args[key]` (a UTF-8 path), optionally relative to `args.baseDir`.
std::filesystem::path resolve_path(const CommandContext& context, const JsonRef& args,
                                   std::string_view key = "path");

/// Resolves an explicit UTF-8 path against an optional base directory.
std::filesystem::path resolve_path(const CommandContext& context, std::string_view value,
                                   std::string_view base_directory);

/// Throws `Error::permission` when the capability fs scope rejects `path`.
void enforce_path_scope(const CommandContext& context, const std::filesystem::path& path);

}  // namespace tauri::plugins::detail
