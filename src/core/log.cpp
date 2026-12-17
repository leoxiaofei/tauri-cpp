// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "tauri/log.hpp"

#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <memory>
#include <mutex>

namespace tauri {
namespace {

std::mutex g_logger_mutex;
std::shared_ptr<spdlog::logger> g_logger;

// The default logger as it is when the process starts. If the default logger is
// a different one by the time init_logger() runs, the host application has
// configured its own logging and tauri-cpp must not replace it.
const std::shared_ptr<spdlog::logger> g_startup_default_logger = spdlog::default_logger();
bool g_uses_host_logger = false;

}  // namespace

void init_logger(std::string level) {
  std::lock_guard<std::mutex> lock(g_logger_mutex);
  if (level.empty()) {
#if defined(NDEBUG)
    level = "info";
#else
    level = "debug";
#endif
  }

  if (spdlog::default_logger() != g_startup_default_logger) {
    // The host already installed its own default logger (for example one that
    // also writes a log file). Keep it, and leave its level to the host.
    g_logger = spdlog::default_logger();
    g_uses_host_logger = true;
    return;
  }

  auto sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
  auto created = std::make_shared<spdlog::logger>("tauri", sink);
  created->set_level(spdlog::level::from_str(level));
  created->flush_on(spdlog::level::warn);
  created->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] %v");
  spdlog::register_or_replace(created);
  spdlog::set_default_logger(created);
  spdlog::set_level(created->level());
  g_logger = std::move(created);
}

std::shared_ptr<spdlog::logger> logger() {
  {
    std::lock_guard<std::mutex> lock(g_logger_mutex);
    if (g_uses_host_logger) return spdlog::default_logger();
    if (g_logger) return g_logger;
  }
  // init_logger() takes the same mutex, so it must run unlocked.
  init_logger();
  std::lock_guard<std::mutex> lock(g_logger_mutex);
  if (g_uses_host_logger) return spdlog::default_logger();
  return g_logger;
}

}  // namespace tauri
