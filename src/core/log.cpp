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
    if (g_logger) return g_logger;
  }
  // init_logger() takes the same mutex, so it must run unlocked.
  init_logger();
  std::lock_guard<std::mutex> lock(g_logger_mutex);
  return g_logger;
}

}  // namespace tauri
