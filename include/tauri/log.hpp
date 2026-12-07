// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Logging facade backed by spdlog.
#pragma once

#include <memory>
#include <string>
#include <string_view>

namespace spdlog {
class logger;
}

namespace tauri {

/// Initializes the global logger. Mirrors `tauri::Builder::log` /
/// `tauri-plugin-log` defaults: INFO in release, DEBUG in debug builds.
void init_logger(std::string level = {});

/// Returns the process-wide tauri logger.
std::shared_ptr<spdlog::logger> logger();

}  // namespace tauri
