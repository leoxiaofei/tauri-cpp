// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Built-in `updater` plugin.

#include "tauri/plugins/updater.hpp"

#include <string>

#include "tauri/app.hpp"
#include "tauri/updater.hpp"

namespace tauri::plugins {
namespace {

Json check(CommandContext& context, const JsonRef&) {
  if (context.app == nullptr) throw Error::runtime("AppHandle is not available");
  Updater updater(updater_config_from_app(*context.app));
  auto result = updater.check();
  if (!result) throw result.error();

  JsonWriter writer;
  if (!result->has_value()) {
    writer.null();
  } else {
    const UpdateInfo& info = **result;
    writer.begin_object();
    writer.key("available").boolean(true);
    writer.key("version").string(info.version);
    writer.key("notes").string(info.notes);
    writer.key("pubDate").string(info.pub_date);
    writer.key("url").string(info.url);
    writer.key("signature").string(info.signature);
    writer.key("currentVersion").string(updater.config().current_version);
    writer.key("target").string(info.target);
    writer.end_object();
  }
  auto parsed = Json::parse(writer.dump());
  if (!parsed) throw parsed.error();
  return std::move(*parsed);
}

std::string download_and_install(CommandContext& context, const JsonRef&) {
  if (context.app == nullptr) throw Error::runtime("AppHandle is not available");
  Updater updater(updater_config_from_app(*context.app));
  auto result = updater.download_and_install();
  if (!result) throw result.error();
  return *result;
}

std::string current_version(CommandContext& context, const JsonRef&) {
  if (context.app == nullptr) throw Error::runtime("AppHandle is not available");
  return context.app->config().version;
}

}  // namespace

CommandRegistry UpdaterPlugin::commands() {
  CommandRegistry registry;
  register_command<check>(registry, "check");
  register_command<download_and_install>(registry, "download_and_install");
  register_command<current_version>(registry, "version");
  return registry;
}

}  // namespace tauri::plugins
