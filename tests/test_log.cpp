// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

// Logging: a default logger installed by the host application is kept.

#include <doctest/doctest.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <memory>
#include <sstream>
#include <string>

#include "tauri/log.hpp"

namespace {

// The default logger as the test process starts; the same one tauri-cpp
// remembers to tell host logging from its own.
const std::shared_ptr<spdlog::logger> startup_default_logger = spdlog::default_logger();

// Installs a logger writing to a string stream and returns both.
struct ProbeLogger {
  std::shared_ptr<std::ostringstream> stream = std::make_shared<std::ostringstream>();
  std::shared_ptr<spdlog::logger> logger =
      std::make_shared<spdlog::logger>("host-probe", std::make_shared<spdlog::sinks::ostream_sink_mt>(*stream));
};

}  // namespace

TEST_CASE("a default logger installed by the host is kept") {
  const auto previous = spdlog::default_logger();
  ProbeLogger probe;
  spdlog::set_default_logger(probe.logger);

  tauri::init_logger("info");
  CHECK(spdlog::default_logger() == probe.logger);
  CHECK(spdlog::get("host-probe") == probe.logger);

  tauri::logger()->info("hello from tauri-cpp");
  CHECK(probe.stream->str().find("hello from tauri-cpp") != std::string::npos);

  // The host stays in control of the level: init_logger must not change it.
  probe.logger->set_level(spdlog::level::err);
  tauri::init_logger("trace");
  CHECK(spdlog::default_logger() == probe.logger);
  CHECK(spdlog::default_logger()->level() == spdlog::level::err);

  spdlog::set_default_logger(previous);
}

TEST_CASE("logger() follows a host that replaces its default logger later") {
  const auto previous = spdlog::default_logger();
  ProbeLogger first;
  spdlog::set_default_logger(first.logger);
  tauri::init_logger("info");

  ProbeLogger second;
  spdlog::set_default_logger(second.logger);
  CHECK(tauri::logger() == second.logger);
  tauri::logger()->info("written to the second host logger");
  CHECK(second.stream->str().find("written to the second host logger") != std::string::npos);
  CHECK(first.stream->str().find("written to the second host logger") == std::string::npos);

  spdlog::set_default_logger(previous);
}

TEST_CASE("without a host logger tauri-cpp installs its own") {
  // Host mode is detected by comparing the default logger with the one spdlog
  // hands out at startup, so put that one back to exercise the standalone path
  // whatever the test order.
  const auto previous = spdlog::default_logger();
  spdlog::set_default_logger(startup_default_logger);
  tauri::init_logger("warn");
  CHECK(spdlog::default_logger() != startup_default_logger);
  CHECK(spdlog::default_logger()->name() == "tauri");
  CHECK(tauri::logger() == spdlog::default_logger());
  CHECK(spdlog::default_logger()->level() == spdlog::level::warn);
  spdlog::set_default_logger(previous);
}
