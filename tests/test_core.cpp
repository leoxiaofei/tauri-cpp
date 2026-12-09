// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include "tauri/async.hpp"
#include "tauri/command.hpp"
#include "tauri/config.hpp"
#include "tauri/event.hpp"
#include "tauri/state.hpp"

#include "core/internal.hpp"

using namespace tauri;

namespace {

struct Counter {
  int value = 0;
};

TAURI_COMMAND(add_numbers, (int, a), (int, b)) { return a + b; }

TAURI_ASYNC_COMMAND(async_add, (int, a), (int, b)) { return a + b; }

TAURI_COMMAND(greeting, (std::string, name), (int, count)) {
  return std::string("Hello, ") + name + " x" + std::to_string(count);
}

TAURI_COMMAND(increment, (State<Counter>, counter), (int, by)) {
  counter->value += by;
  return counter->value;
}

TAURI_COMMAND_NO_ARGS(ping) { return std::string("pong"); }

}  // namespace

TEST_CASE("state manager stores and retrieves typed state") {
  StateManager state;
  CHECK(state.manage<Counter>(Counter{41}));
  CHECK_FALSE(state.manage<Counter>(Counter{1}));
  CHECK(state.contains<Counter>());
  CHECK(state.get<Counter>()->value == 41);
  CHECK(state.try_get<Counter>().has_value());
  CHECK_FALSE(state.try_get<std::string>().has_value());
  CHECK_THROWS((void)state.get<std::string>());
  CHECK(state.remove<Counter>());
  CHECK_FALSE(state.contains<Counter>());
}

TEST_CASE("event listeners respect targets and once") {
  Listeners listeners;
  std::vector<std::string> received;

  const EventId any_id = listeners.listen(
      "update", [&](const Event& event) { received.push_back("any:" + event.payload()); });
  listeners.listen(
      "update", [&](const Event&) { received.push_back("window:main"); },
      EventTarget::window("main"));
  listeners.listen(
      "update", [&](const Event&) { received.push_back("window:other"); },
      EventTarget::window("other"));
  listeners.listen(
      "update", [&](const Event&) { received.push_back("once"); }, EventTarget::any(), true);

  CHECK(listeners.listener_count("update") == 4);

  listeners.emit(EmitArgs::create("update", "payload-1"), EventTarget::window("main"));
  REQUIRE(received.size() == 3);
  CHECK(received[0] == "any:\"payload-1\"");
  CHECK(received[1] == "window:main");
  CHECK(received[2] == "once");

  listeners.emit(EmitArgs::create("update", "payload-2"), EventTarget::window("main"));
  CHECK(received.size() == 5);  // once listener is gone, "other" never matched
  CHECK(listeners.listener_count("update") == 3);

  CHECK(listeners.unlisten(any_id));
  CHECK_FALSE(listeners.unlisten(any_id));
}

TEST_CASE("event name validation") {
  CHECK(Listeners::validate_event_name("update-ready").has_value());
  CHECK(Listeners::validate_event_name("plugin:event/listen").has_value());
  CHECK_FALSE(Listeners::validate_event_name("bad event").has_value());
  CHECK_FALSE(Listeners::validate_event_name("").has_value());
}

TEST_CASE("config parses windows and app metadata") {
  const char* text = R"({
    "productName": "Tauri C++",
    "version": "1.2.3",
    "identifier": "com.example.tauri-cpp",
    "build": { "frontendDist": "../frontend", "devUrl": "http://localhost:1420" },
    "app": {
      "withGlobalTauri": true,
      "windows": [
        { "label": "main", "title": "Main", "width": 1024, "height": 768, "resizable": false,
          "alwaysOnTop": true },
        { "label": "settings", "url": "settings.html", "center": true, "x": 10, "y": 20 }
      ],
      "security": { "csp": "default-src 'self'" }
    },
    "bundle": { "active": true, "targets": ["nsis"], "icon": ["icons/icon.ico"] }
  })";

  auto config = Config::parse(text);
  REQUIRE(config.has_value());
  CHECK(config->product_name == "Tauri C++");
  CHECK(config->version == "1.2.3");
  CHECK(config->identifier == "com.example.tauri-cpp");
  CHECK(config->build.frontend_dist == "../frontend");
  CHECK(config->app.with_global_tauri);
  REQUIRE(config->app.windows.size() == 2);
  CHECK(config->app.windows[0].label == "main");
  CHECK(config->app.windows[0].width == 1024);
  CHECK_FALSE(config->app.windows[0].resizable);
  CHECK(config->app.windows[0].always_on_top);
  CHECK(config->app.windows[1].url == "settings.html");
  CHECK(config->app.windows[1].center);
  REQUIRE(config->app.windows[1].x.has_value());
  CHECK(*config->app.windows[1].x == 10.0);
  CHECK(config->app.security.csp == "default-src 'self'");
  REQUIRE(config->bundle.targets.size() == 1);
  CHECK(config->bundle.targets[0] == "nsis");
  CHECK(config->window_config("settings") != nullptr);
  CHECK(config->window_config("missing") == nullptr);
}

TEST_CASE("config rejects invalid documents") {
  CHECK_FALSE(Config::parse("{").has_value());
  CHECK_FALSE(Config::parse("[]").has_value());
}

namespace {

struct Dispatch {
  CommandRegistry registry = generate_handler<add_numbers, async_add, greeting, increment, ping>();
  StateManager state;
  CommandContext context;
  std::vector<Response> responses;

  Dispatch() {
    state.manage<Counter>(Counter{0});
    context.state = &state;
  }

  Response call(std::string_view command, std::string_view payload_json) {
    auto payload = Json::parse(payload_json);
    REQUIRE(payload.has_value());
    ResponseSender sender([this](Response response) { responses.push_back(std::move(response)); });
    const bool handled = registry.invoke(command, context, payload->ref(), sender);
    if (!handled) return Response::err("command not found");
    REQUIRE_FALSE(responses.empty());
    Response response = std::move(responses.back());
    responses.pop_back();
    return response;
  }
};

}  // namespace

TEST_CASE("command dispatch decodes typed arguments") {
  Dispatch dispatch;
  const auto response = dispatch.call("add_numbers", R"({"a":2,"b":40})");
  CHECK(response.ok);
  CHECK(response.body == "42");

  const auto greeting = dispatch.call("greeting", R"({"name":"Tauri","count":2})");
  CHECK(greeting.ok);
  CHECK(greeting.body == "\"Hello, Tauri x2\"");

  const auto ping = dispatch.call("ping", "{}");
  CHECK(ping.ok);
  CHECK(ping.body == "\"pong\"");
}

TEST_CASE("command dispatch injects managed state") {
  Dispatch dispatch;
  CHECK(dispatch.call("increment", R"({"by":5})").body == "5");
  CHECK(dispatch.call("increment", R"({"by":2})").body == "7");
  CHECK(dispatch.state.get<Counter>()->value == 7);
}

TEST_CASE("command errors are serialized") {
  Dispatch dispatch;
  const auto missing = dispatch.call("add_numbers", R"({"a":1})");
  CHECK_FALSE(missing.ok);
  CHECK(missing.body.find("missing field") != std::string::npos);

  const auto unknown = dispatch.call("nope", "{}");
  CHECK_FALSE(unknown.ok);
}

TEST_CASE("async commands respond from the worker pool") {
  std::mutex mutex;
  std::condition_variable cv;
  bool done = false;
  std::string body;

  CommandRegistry registry = generate_handler<async_add>();
  CommandContext context;
  auto payload = Json::parse(R"({"a":20,"b":22})");
  REQUIRE(payload.has_value());
  ResponseSender sender([&](Response response) {
    std::lock_guard<std::mutex> lock(mutex);
    body = std::move(response.body);
    done = true;
    cv.notify_all();
  });
  registry.invoke("async_add", context, payload->ref(), sender);

  std::unique_lock<std::mutex> lock(mutex);
  CHECK(cv.wait_for(lock, std::chrono::seconds(5), [&] { return done; }));
  CHECK(body == "42");
}

TEST_CASE("numeric arguments are range checked") {
  CHECK(from_json<std::uint8_t>(JsonRef{}).has_value() == false);
  auto document = Json::parse(R"({"value":300})");
  REQUIRE(document.has_value());
  CHECK_FALSE(from_json<std::uint8_t>(document->ref().get("value")).has_value());
  auto huge = Json::parse(R"({"value":1e300})");
  REQUIRE(huge.has_value());
  CHECK(json_int_or(huge->ref(), "value", 7) == 7);
}

TEST_CASE("plain-text error messages stay strings") {
  const auto error = InvokeError::from_message("123");
  CHECK(error.value().dump() == "\"123\"");
}

TEST_CASE("IPC origin helpers trust only configured origins") {
  Config config;
  config.build.dev_url = "http://localhost:5173";

  CHECK(detail::is_same_origin("https://tauri.localhost/index.html", "https://tauri.localhost/"));
  CHECK_FALSE(detail::is_same_origin("https://tauri.localhost.evil.test/index.html",
                                     "https://tauri.localhost/"));
  CHECK(detail::is_trusted_ipc_origin("http://localhost:5173/app", config));
  CHECK_FALSE(detail::is_trusted_ipc_origin("https://evil.example/app", config));
}

TEST_CASE("asset CSP is injected into HTML responses") {
  Config config;
  config.app.security.csp = "default-src 'self'";
  const std::string html = "<html><head><title>x</title></head><body></body></html>";

  const auto injected = detail::apply_asset_csp(html, config);
  CHECK(injected.find(
            "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'self'\">") !=
        std::string::npos);
  CHECK(injected.find("<head>") != std::string::npos);

  config.app.security.dangerous_disable_asset_csp_modification = true;
  CHECK(detail::apply_asset_csp(html, config) == html);
}
