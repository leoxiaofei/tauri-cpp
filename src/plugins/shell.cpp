// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `shell` plugin.

#include "tauri/plugins/shell.hpp"

#include <string>

#include "runtime_common.hpp"

namespace tauri::plugins {
namespace {

void open(CommandContext&, const JsonRef& args) {
  const JsonRef path = args.require("path");
  if (!path.is_string()) throw Error::invalid_args("`path` must be a string");
  auto result = detail::shell_open(std::string(path.str()));
  if (!result) throw result.error();
}

}  // namespace

CommandRegistry ShellPlugin::commands() {
  CommandRegistry registry;
  register_command<open>(registry, "open");
  return registry;
}

}  // namespace tauri::plugins
