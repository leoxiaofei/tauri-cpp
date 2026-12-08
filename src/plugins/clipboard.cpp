// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `clipboard` plugin.

#include "tauri/plugins/clipboard.hpp"

#include <string>

#include "runtime_common.hpp"

namespace tauri::plugins {
namespace {

std::string read_text(CommandContext&, const JsonRef&) {
  auto result = detail::clipboard_read_text();
  if (!result) throw result.error();
  return *result;
}

void write_text(CommandContext&, const JsonRef& args) {
  const JsonRef text = args.require("text");
  if (!text.is_string()) throw Error::invalid_args("`text` must be a string");
  auto result = detail::clipboard_write_text(std::string(text.str()));
  if (!result) throw result.error();
}

bool has_text(CommandContext&, const JsonRef&) { return detail::clipboard_has_text(); }

}  // namespace

CommandRegistry ClipboardPlugin::commands() {
  CommandRegistry registry;
  register_command<read_text>(registry, "read_text");
  register_command<write_text>(registry, "write_text");
  register_command<has_text>(registry, "has_text");
  return registry;
}

}  // namespace tauri::plugins
