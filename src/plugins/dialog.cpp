// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `dialog` plugin.

#include "tauri/plugins/dialog.hpp"

#include <string>
#include <vector>

#include "runtime_common.hpp"

namespace tauri::plugins {
namespace {

detail::FileDialogOptions parse_options(const JsonRef& args) {
  detail::FileDialogOptions options;
  options.title = json_string_or(args, "title", "");
  options.default_path = json_string_or(args, "defaultPath", "");
  options.filters = json_string_or(args, "filters", "");
  options.directory = json_bool_or(args, "directory", false);
  options.multiple = json_bool_or(args, "multiple", false);
  return options;
}

std::vector<std::string> open(CommandContext&, const JsonRef& args) {
  auto options = parse_options(args);
  auto result = detail::dialog_open(options);
  if (!result) throw result.error();
  return result->paths;
}

std::string save(CommandContext&, const JsonRef& args) {
  auto options = parse_options(args);
  auto result = detail::dialog_save(options);
  if (!result) throw result.error();
  return *result;
}

void message(CommandContext&, const JsonRef& args) {
  const std::string title = json_string_or(args, "title", "");
  const JsonRef message_value = args.require("message");
  if (!message_value.is_string()) throw Error::invalid_args("`message` must be a string");
  const std::string kind = json_string_or(args, "kind", "info");
  auto result = detail::dialog_message(title, std::string(message_value.str()), kind);
  if (!result) throw result.error();
}

}  // namespace

CommandRegistry DialogPlugin::commands() {
  CommandRegistry registry;
  register_command<open>(registry, "open");
  register_command<save>(registry, "save");
  register_command<message>(registry, "message");
  return registry;
}

}  // namespace tauri::plugins
