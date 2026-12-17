// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Application core: IPC dispatch, event routing and built-in commands.

#include "internal.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <utility>

#include "runtime.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"
#include "tauri/path.hpp"

namespace tauri::detail {
namespace {

using tauri::path::BaseDirectory;
using tauri::path::PathResolver;

std::shared_ptr<WebviewCore> resolve_target(const CommandContext& ctx, const JsonRef& args) {
  auto label = args.get("label");
  if (label.is_string() && !label.str().empty()) {
    auto core = ctx.app != nullptr ? ctx.app->core() : nullptr;
    if (core) {
      auto webview = core->get_webview(label.str());
      if (webview) return webview;
    }
    throw Error::window("window `" + std::string(label.str()) + "` not found");
  }
  if (ctx.window != nullptr) return ctx.window->impl();
  throw Error::window("no current window for this command");
}

EventTarget parse_target(const JsonRef& value) {
  if (!value.is_object()) return EventTarget::any();
  auto kind = value.get("kind");
  const std::string kind_name = kind.is_string() ? std::string(kind.str()) : "Any";
  auto label_value = value.get("label");
  const std::string label = label_value.is_string() ? std::string(label_value.str()) : "";
  if (kind_name == "App") return EventTarget::app();
  if (kind_name == "AnyLabel") return EventTarget::labeled(label);
  if (kind_name == "Window") return EventTarget::window(label);
  if (kind_name == "Webview") return EventTarget::webview(label);
  if (kind_name == "WebviewWindow") return EventTarget::webview_window(label);
  return EventTarget::any();
}

Theme parse_theme(const JsonRef& value) {
  if (value.is_string()) {
    const auto name = value.str();
    if (name == "dark") return Theme::Dark;
    if (name == "light") return Theme::Light;
    if (name == "auto") return Theme::Auto;
  }
  return Theme::Auto;
}

bool same_origin(std::string_view url, std::string_view origin) {
  if (url.empty() || origin.empty()) return false;
  const std::size_t scheme_end = origin.find("://");
  if (scheme_end == std::string_view::npos) return false;
  const std::size_t origin_end = origin.find('/', scheme_end + 3);
  const std::string_view prefix =
      origin_end == std::string_view::npos ? origin : origin.substr(0, origin_end);
  if (url.size() < prefix.size() || url.compare(0, prefix.size(), prefix) != 0) return false;
  if (url.size() == prefix.size()) return true;
  const char next = url[prefix.size()];
  return next == '/' || next == '?' || next == '#';
}

bool constant_time_equals(std::string_view left, std::string_view right) {
  if (left.size() != right.size()) return false;
  unsigned char difference = 0;
  for (std::size_t index = 0; index < left.size(); ++index) {
    difference |=
        static_cast<unsigned char>(left[index]) ^ static_cast<unsigned char>(right[index]);
  }
  return difference == 0;
}

int safe_int(double value) {
  if (!std::isfinite(value)) return 0;
  if (value >= static_cast<double>(INT_MAX)) return INT_MAX;
  if (value <= static_cast<double>(INT_MIN)) return INT_MIN;
  return static_cast<int>(value);
}

std::string base64_encode(std::string_view bytes) {
  static constexpr char kAlphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((bytes.size() + 2) / 3) * 4);
  for (std::size_t index = 0; index < bytes.size(); index += 3) {
    const unsigned char a = static_cast<unsigned char>(bytes[index]);
    const unsigned char b =
        index + 1 < bytes.size() ? static_cast<unsigned char>(bytes[index + 1]) : 0;
    const unsigned char c =
        index + 2 < bytes.size() ? static_cast<unsigned char>(bytes[index + 2]) : 0;
    out.push_back(kAlphabet[a >> 2]);
    out.push_back(kAlphabet[((a & 0x03) << 4) | (b >> 4)]);
    out.push_back(index + 1 < bytes.size() ? kAlphabet[((b & 0x0F) << 2) | (c >> 6)] : '=');
    out.push_back(index + 2 < bytes.size() ? kAlphabet[c & 0x3F] : '=');
  }
  return out;
}

// ---------------------------------------------------------------------------
// Window commands
// ---------------------------------------------------------------------------

void window_set_title(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  window->window->set_title(std::string(args.require("value").str()));
}

std::string window_title(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->title();
}

void window_set_size(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  double width = args.require("width").as_f64();
  double height = args.require("height").as_f64();
  if (!json_bool_or(args, "physical", false)) {
    const double scale = window->window->scale_factor();
    width *= scale;
    height *= scale;
  }
  window->window->set_size(safe_int(width), safe_int(height));
}

Json window_size_json(const PhysicalSize& size) {
  auto parsed = Json::parse(std::string("{\"width\":") + std::to_string(size.width) +
                            ",\"height\":" + std::to_string(size.height) + ",\"physical\":true}");
  return parsed ? std::move(*parsed) : Json{};
}

Json window_position_json(const PhysicalPosition& position) {
  auto parsed = Json::parse(std::string("{\"x\":") + std::to_string(position.x) +
                            ",\"y\":" + std::to_string(position.y) + ",\"physical\":true}");
  return parsed ? std::move(*parsed) : Json{};
}

Json window_inner_size(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  return window_size_json(window->window->inner_size());
}

Json window_outer_position(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  return window_position_json(window->window->outer_position());
}

void window_set_position(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  double x = args.require("x").as_f64();
  double y = args.require("y").as_f64();
  if (!json_bool_or(args, "physical", false)) {
    const double scale = window->window->scale_factor();
    x *= scale;
    y *= scale;
  }
  window->window->set_position(safe_int(x), safe_int(y));
}

void window_close(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  window->window->request_close();
}

void window_destroy(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  window->window->force_destroy();
}

void window_show(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  window->window->set_visible(true);
  window->is_visible = true;
}

void window_hide(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  window->window->set_visible(false);
  window->is_visible = false;
}

void window_set_visible(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  const bool visible = args.require("value").as_bool();
  window->window->set_visible(visible);
  window->is_visible = visible;
}

bool window_is_visible(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->is_visible();
}

void window_set_focus(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_focus();
}

void window_center(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->center();
}

void window_set_resizable(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_resizable(args.require("value").as_bool());
}

bool window_is_resizable(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->is_resizable();
}

void window_set_decorations(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_decorations(args.require("value").as_bool());
}

bool window_is_decorated(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->is_decorated();
}

void window_set_always_on_top(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_always_on_top(args.require("value").as_bool());
}

bool window_is_always_on_top(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->is_always_on_top();
}

void window_set_fullscreen(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_fullscreen(args.require("value").as_bool());
}

bool window_is_fullscreen(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->is_fullscreen();
}

void window_maximize(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_maximized(true);
}

void window_unmaximize(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_maximized(false);
}

bool window_is_maximized(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->is_maximized();
}

void window_minimize(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_minimized(true);
}

void window_unminimize(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_minimized(false);
}

bool window_is_minimized(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->is_minimized();
}

double window_scale_factor(CommandContext& ctx, const JsonRef& args) {
  return resolve_target(ctx, args)->window->scale_factor();
}

void window_set_theme(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->set_theme(parse_theme(args.get("value")));
}

std::string window_theme(CommandContext& ctx, const JsonRef& args) {
  switch (resolve_target(ctx, args)->window->theme()) {
    case Theme::Dark: return "dark";
    case Theme::Light: return "light";
    case Theme::Auto:
    default: return "auto";
  }
}

void window_start_dragging(CommandContext& ctx, const JsonRef& args) {
  resolve_target(ctx, args)->window->start_dragging();
}

Json window_all(CommandContext& ctx, const JsonRef&) {
  auto core = ctx.app->core();
  std::vector<std::string> labels;
  {
    std::lock_guard<std::mutex> lock(core->mutex);
    for (const auto& [label, webview] : core->webviews) {
      (void)webview;
      labels.push_back(label);
    }
  }
  JsonWriter writer;
  writer.begin_array();
  for (const auto& label : labels) writer.string(label);
  writer.end_array();
  auto parsed = Json::parse(writer.dump());
  return parsed ? std::move(*parsed) : Json{};
}

// ---------------------------------------------------------------------------
// Webview / app / path commands
// ---------------------------------------------------------------------------

void webview_eval(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  window->eval(std::string(args.require("script").str()));
}

std::string webview_url(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  if (window->webview) return window->webview->url();
  return window->current_url;
}

void webview_open_devtools(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  if (window->webview) window->webview->open_devtools();
}

void webview_close_devtools(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  if (window->webview) window->webview->close_devtools();
}

void webview_set_zoom(CommandContext& ctx, const JsonRef& args) {
  auto window = resolve_target(ctx, args);
  const double scale = args.require("scale").as_f64();
  window->zoom_factor = scale;
  if (window->webview) window->webview->set_zoom(scale);
}

std::string app_version(CommandContext& ctx, const JsonRef&) { return ctx.app->config().version; }

std::string app_name(CommandContext& ctx, const JsonRef&) { return ctx.app->config().product_name; }

std::string app_identifier(CommandContext& ctx, const JsonRef&) {
  return ctx.app->config().identifier;
}

std::string app_tauri_version(CommandContext& ctx, const JsonRef&) {
  return ctx.app->core()->tauri_version;
}

void app_exit(CommandContext& ctx, const JsonRef& args) {
  ctx.app->exit(static_cast<int>(json_int_or(args, "code", 0)));
}

void app_restart(CommandContext& ctx, const JsonRef&) { ctx.app->restart(); }

void menu_click(CommandContext& ctx, const JsonRef& args) {
  if (ctx.app == nullptr) throw Error::runtime("AppHandle is not available");
  const JsonRef id = args.require("id");
  if (!id.is_string()) throw Error::invalid_args("`id` must be a string");
  const std::string label = json_string_or(args, "label", "");
  ctx.app->core()->handle_menu_click(std::string(id.str()), label);
}

bool window_has_menu(CommandContext& ctx, const JsonRef& args) {
  if (ctx.app == nullptr) throw Error::runtime("AppHandle is not available");
  const std::string label = json_string_or(args, "label", "main");
  auto webview = ctx.app->core()->get_webview(label);
  if (!webview) throw Error::window("window `" + label + "` not found");
  return webview->window_handle().has_menu();
}

void menu_set_window_menu(CommandContext& ctx, const JsonRef& args) {
  if (ctx.app == nullptr) throw Error::runtime("AppHandle is not available");
  const JsonRef label = args.require("label");
  if (!label.is_string()) throw Error::invalid_args("`label` must be a string");
  auto core = ctx.app->core();
  auto webview = core->get_webview(label.str());
  if (!webview) throw Error::window("window `" + std::string(label.str()) + "` not found");
  auto menu = menu_from_json(args.get("items"));
  if (!menu) throw menu.error();
  auto result = webview->window_handle().set_menu(std::move(*menu));
  if (!result) throw result.error();
}

void menu_remove_window_menu(CommandContext& ctx, const JsonRef& args) {
  if (ctx.app == nullptr) throw Error::runtime("AppHandle is not available");
  const JsonRef label = args.require("label");
  if (!label.is_string()) throw Error::invalid_args("`label` must be a string");
  auto core = ctx.app->core();
  auto webview = core->get_webview(label.str());
  if (!webview) throw Error::window("window `" + std::string(label.str()) + "` not found");
  auto result = webview->window_handle().remove_menu();
  if (!result) throw result.error();
}

bool parse_base_directory(std::string_view name, BaseDirectory& out) {
  static const std::unordered_map<std::string_view, BaseDirectory> kDirectories = {
      {"Audio", BaseDirectory::Audio},
      {"Cache", BaseDirectory::Cache},
      {"Config", BaseDirectory::Config},
      {"Data", BaseDirectory::Data},
      {"LocalData", BaseDirectory::LocalData},
      {"Document", BaseDirectory::Document},
      {"Download", BaseDirectory::Download},
      {"Picture", BaseDirectory::Picture},
      {"Public", BaseDirectory::Public},
      {"Video", BaseDirectory::Video},
      {"Resource", BaseDirectory::Resource},
      {"Temp", BaseDirectory::Temp},
      {"AppConfig", BaseDirectory::AppConfig},
      {"AppData", BaseDirectory::AppData},
      {"AppLocalData", BaseDirectory::AppLocalData},
      {"AppCache", BaseDirectory::AppCache},
      {"AppLog", BaseDirectory::AppLog},
      {"Desktop", BaseDirectory::Desktop},
      {"Executable", BaseDirectory::Executable},
      {"Runtime", BaseDirectory::Runtime},
      {"Home", BaseDirectory::Home},
  };
  auto it = kDirectories.find(name);
  if (it == kDirectories.end()) return false;
  out = it->second;
  return true;
}

std::string path_resolve(CommandContext& ctx, const JsonRef& args) {
  BaseDirectory directory = BaseDirectory::AppData;
  auto directory_value = args.get("directory");
  if (directory_value.is_string() && !parse_base_directory(directory_value.str(), directory)) {
    throw Error::invalid_args("unknown base directory `" + std::string(directory_value.str()) +
                              "`");
  }
  const std::string relative =
      args.get("path").is_string() ? std::string(args.get("path").str()) : "";
  PathResolver resolver(ctx.app->config().product_name, ctx.app->config().version, {});
  auto resolved = resolver.resolve(relative, directory);
  if (!resolved) throw resolved.error();
  return resolved->string();
}

// ---------------------------------------------------------------------------
// Event commands
// ---------------------------------------------------------------------------

void event_listen(CommandContext& ctx, const JsonRef& args) {
  const std::string event(args.require("event").str());
  if (auto valid = Listeners::validate_event_name(event); !valid) throw valid.error();
  const auto handler = static_cast<std::uint32_t>(args.require("handler").as_u64());
  const EventTarget target = parse_target(args.get("target"));
  auto window = resolve_target(ctx, args);
  auto core = ctx.app->core();
  std::lock_guard<std::mutex> lock(core->mutex);
  core->js_listeners.push_back(JsListenerEntry{window->label, event, target, handler});
}

void event_unlisten(CommandContext& ctx, const JsonRef& args) {
  const std::string event(args.require("event").str());
  if (auto valid = Listeners::validate_event_name(event); !valid) throw valid.error();
  const auto handler = static_cast<std::uint32_t>(args.require("eventId").as_u64());
  auto window = resolve_target(ctx, args);
  auto core = ctx.app->core();
  std::lock_guard<std::mutex> lock(core->mutex);
  auto& list = core->js_listeners;
  list.erase(std::remove_if(list.begin(), list.end(),
                            [&](const JsListenerEntry& entry) {
                              return entry.label == window->label && entry.event == event &&
                                     entry.handler == handler;
                            }),
             list.end());
}

void event_emit(CommandContext& ctx, const JsonRef& args) {
  const std::string event(args.require("event").str());
  if (auto valid = Listeners::validate_event_name(event); !valid) throw valid.error();
  auto payload = args.get("payload");
  const std::string payload_json = payload.valid() ? to_json_string(payload) : "null";
  ctx.app->core()->emit_event(EmitArgs(event, payload_json), EventTarget::any());
}

void event_emit_to(CommandContext& ctx, const JsonRef& args) {
  const std::string event(args.require("event").str());
  if (auto valid = Listeners::validate_event_name(event); !valid) throw valid.error();
  auto payload = args.get("payload");
  const std::string payload_json = payload.valid() ? to_json_string(payload) : "null";
  ctx.app->core()->emit_event(EmitArgs(event, payload_json), parse_target(args.get("target")));
}

template <auto Function>
void command_entry(CommandContext& ctx, const JsonRef& args, const ResponseSender& sender) {
  try {
    run_and_send([&]() -> decltype(auto) { return Function(ctx, args); }, sender);
  } catch (const std::exception& error) {
    sender.send(Response::err(InvokeError::from_error(error)));
  }
}

template <auto Function>
void add_command(CommandRegistry& registry, std::string_view name) {
  register_command<Function>(registry, name);
}

}  // namespace

bool is_same_origin(std::string_view url, std::string_view origin) {
  return same_origin(url, origin);
}

bool is_trusted_ipc_origin(std::string_view url, const Config& config,
                           const std::unordered_map<std::string, UriSchemeHandler>& schemes) {
  if (url == "about:blank") return true;
  static constexpr std::string_view kLocalOrigins[] = {
      "https://tauri.localhost/", "http://tauri.localhost/", "tauri://localhost/"};
  for (const auto origin : kLocalOrigins) {
    if (same_origin(url, origin)) return true;
  }
  if (same_origin(url, config.build.dev_url)) return true;
  for (const auto& window : config.app.windows) {
    if (same_origin(url, window.url)) return true;
  }
  for (const auto& [scheme, handler] : schemes) {
    (void)handler;
    if (same_origin(url, "https://" + scheme + ".localhost/")) return true;
  }
  return false;
}

std::string apply_asset_csp(std::string body, const Config& config) {
  const auto& security = config.app.security;
  if (security.csp.empty() || security.dangerous_disable_asset_csp_modification) return body;

  std::string lowered = body.substr(0, std::min<std::size_t>(body.size(), 8192));
  std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  std::size_t position = lowered.find("<head");
  const bool has_head = position != std::string::npos;
  if (!has_head) position = lowered.find("<html");
  if (position == std::string::npos) return body;

  JsonWriter writer;
  writer.string(security.csp);
  const std::string meta =
      "<meta http-equiv=\"Content-Security-Policy\" content=" + writer.dump() + ">";
  if (has_head) {
    const std::size_t end = body.find('>', position);
    if (end != std::string::npos) {
      body.insert(end + 1, meta);
      return body;
    }
  }
  body.insert(position, meta);
  return body;
}

// ---------------------------------------------------------------------------
// AppCore
// ---------------------------------------------------------------------------

AppCore::AppCore() {
#if defined(TAURI_CPP_VERSION)
  tauri_version = TAURI_CPP_VERSION;
#endif
  register_builtin_commands();
}
AppCore::~AppCore() = default;

AppHandle AppCore::handle() { return AppHandle(shared_from_this()); }

std::shared_ptr<WebviewCore> AppCore::get_webview(std::string_view label) const {
  std::lock_guard<std::mutex> lock(mutex);
  auto it = webviews.find(std::string(label));
  return it == webviews.end() ? nullptr : it->second;
}

void AppCore::register_webview(std::shared_ptr<WebviewCore> webview) {
  std::lock_guard<std::mutex> lock(mutex);
  webviews[webview->label] = std::move(webview);
}

void AppCore::unregister_webview(std::string_view label) {
  std::lock_guard<std::mutex> lock(mutex);
  // Keep the webview alive until after this function returns: the caller is
  // usually a platform callback holding only a raw WebviewCore*.
  std::shared_ptr<WebviewCore> keep_alive;
  auto it = webviews.find(std::string(label));
  if (it != webviews.end()) {
    keep_alive = it->second;
    webviews.erase(it);
  }
  js_listeners.erase(
      std::remove_if(js_listeners.begin(), js_listeners.end(),
                     [&](const JsListenerEntry& entry) { return entry.label == label; }),
      js_listeners.end());
}

void AppCore::register_builtin_commands() {
  add_command<window_set_title>(commands, "plugin:window|set_title");
  add_command<window_title>(commands, "plugin:window|title");
  add_command<window_set_size>(commands, "plugin:window|set_size");
  add_command<window_set_position>(commands, "plugin:window|set_position");
  add_command<window_close>(commands, "plugin:window|close");
  add_command<window_destroy>(commands, "plugin:window|destroy");
  add_command<window_show>(commands, "plugin:window|show");
  add_command<window_hide>(commands, "plugin:window|hide");
  add_command<window_set_visible>(commands, "plugin:window|set_visible");
  add_command<window_is_visible>(commands, "plugin:window|is_visible");
  add_command<window_set_focus>(commands, "plugin:window|set_focus");
  add_command<window_center>(commands, "plugin:window|center");
  add_command<window_set_resizable>(commands, "plugin:window|set_resizable");
  add_command<window_is_resizable>(commands, "plugin:window|is_resizable");
  add_command<window_set_decorations>(commands, "plugin:window|set_decorations");
  add_command<window_is_decorated>(commands, "plugin:window|is_decorated");
  add_command<window_set_always_on_top>(commands, "plugin:window|set_always_on_top");
  add_command<window_is_always_on_top>(commands, "plugin:window|is_always_on_top");
  add_command<window_set_fullscreen>(commands, "plugin:window|set_fullscreen");
  add_command<window_is_fullscreen>(commands, "plugin:window|is_fullscreen");
  add_command<window_maximize>(commands, "plugin:window|maximize");
  add_command<window_unmaximize>(commands, "plugin:window|unmaximize");
  add_command<window_is_maximized>(commands, "plugin:window|is_maximized");
  add_command<window_minimize>(commands, "plugin:window|minimize");
  add_command<window_unminimize>(commands, "plugin:window|unminimize");
  add_command<window_is_minimized>(commands, "plugin:window|is_minimized");
  add_command<window_scale_factor>(commands, "plugin:window|scale_factor");
  add_command<window_set_theme>(commands, "plugin:window|set_theme");
  add_command<window_theme>(commands, "plugin:window|theme");
  add_command<window_start_dragging>(commands, "plugin:window|start_dragging");
  add_command<window_all>(commands, "plugin:window|all");
  add_command<window_inner_size>(commands, "plugin:window|inner_size");
  add_command<window_outer_position>(commands, "plugin:window|outer_position");
  add_command<webview_eval>(commands, "plugin:webview|eval");
  add_command<webview_url>(commands, "plugin:webview|url");
  add_command<webview_open_devtools>(commands, "plugin:webview|open_devtools");
  add_command<webview_close_devtools>(commands, "plugin:webview|close_devtools");
  add_command<webview_set_zoom>(commands, "plugin:webview|set_zoom");
  add_command<app_version>(commands, "plugin:app|version");
  add_command<app_name>(commands, "plugin:app|name");
  add_command<app_identifier>(commands, "plugin:app|identifier");
  add_command<app_tauri_version>(commands, "plugin:app|tauri_version");
  add_command<app_exit>(commands, "plugin:app|exit");
  add_command<app_restart>(commands, "plugin:app|restart");
  add_command<path_resolve>(commands, "plugin:path|resolve");
  add_command<event_listen>(commands, "plugin:event|listen");
  add_command<event_unlisten>(commands, "plugin:event|unlisten");
  add_command<event_emit>(commands, "plugin:event|emit");
  add_command<event_emit_to>(commands, "plugin:event|emit_to");
  add_command<window_has_menu>(commands, "plugin:window|has_menu");
  add_command<menu_click>(commands, "plugin:menu|click");
  add_command<menu_set_window_menu>(commands, "plugin:menu|set_window_menu");
  add_command<menu_remove_window_menu>(commands, "plugin:menu|remove_window_menu");
}

void AppCore::install_default_scripts() {
  initialization_scripts.insert(initialization_scripts.begin(),
                                default_initialization_script(invoke_key));
  if (config.app.security.freeze_prototype) {
    initialization_scripts.push_back(
        "(function(){try{Object.freeze(Object.prototype);Object.freeze(Function.prototype);}"
        "catch(e){}})();");
  }
}

void AppCore::emit_event(const EmitArgs& args, const EventTarget& target) {
  listeners.emit(args, target);

  std::vector<std::pair<std::shared_ptr<WebviewCore>, std::vector<std::uint32_t>>> batches;
  {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto& entry : js_listeners) {
      if (entry.event != args.event()) continue;
      if (!target.matches(entry.target)) continue;
      auto it = webviews.find(entry.label);
      if (it == webviews.end() || !it->second) continue;
      auto& batch = batches;
      auto existing = std::find_if(batch.begin(), batch.end(), [&](const auto& item) {
        return item.first.get() == it->second.get();
      });
      if (existing != batch.end()) {
        existing->second.push_back(entry.handler);
      } else {
        batch.emplace_back(it->second, std::vector<std::uint32_t>{entry.handler});
      }
    }
  }

  for (auto& [webview, ids] : batches) {
    webview->post_json(make_event_message(args, ids));
  }
}

void AppCore::handle_ipc_message(const std::shared_ptr<WebviewCore>& webview,
                                 std::string_view json) {
  auto document = Json::parse(json);
  if (!document) {
    logger()->warn("invalid IPC payload: {}", document.error().message());
    return;
  }
  const JsonRef root = document->ref();
  if (!root.is_object()) return;

  const JsonRef command = root.get("cmd");
  if (!command.is_string()) return;
  const auto callback_id = static_cast<std::uint32_t>(json_int_or(root, "callbackId", 0));
  const auto error_id = static_cast<std::uint32_t>(json_int_or(root, "errorId", 0));

  JsonRef payload = root.get("payload");
  if (!payload.is_object()) {
    static const Json empty_object = [] {
      auto parsed = Json::parse("{}");
      return parsed ? std::move(*parsed) : Json{};
    }();
    payload = empty_object.ref();
  }

  std::weak_ptr<WebviewCore> weak = webview;
  ResponseSender sender([weak, callback_id, error_id](Response response) {
    const std::uint32_t id = response.ok ? callback_id : error_id;
    std::string message = make_response_message(id, response);
    async_runtime::run_on_main_thread([weak, message = std::move(message)]() {
      if (auto locked = weak.lock()) {
        locked->post_json(message);
      }
    });
  });

  const JsonRef provided_key = root.get("invokeKey");
  if (!provided_key.is_string() || !constant_time_equals(provided_key.str(), invoke_key)) {
    logger()->warn("rejected IPC message with an invalid invoke key from window `{}`",
                   webview->label);
    sender.send(Response::err("invalid invoke key"));
    return;
  }

  AppHandle app_handle = handle();
  WebviewWindow window(webview);
  Request request(*document, payload, nullptr);
  const std::string command_name(command.str());
  if (!capabilities.allows(command_name, webview->label)) {
    logger()->warn("capability denied `{}` for window `{}`", command_name, webview->label);
    sender.send(Response::err("command `" + command_name +
                              "` is not allowed by the application capabilities"));
    return;
  }

  std::weak_ptr<AppCore> weak_core = shared_from_this();
  const std::string window_label = webview->label;
  CommandContext context;
  context.app = &app_handle;
  context.window = &window;
  context.state = &state;
  context.request = &request;
  context.window_label = window_label;
  context.path_allowed = [weak_core, window_label,
                          command_name](const std::filesystem::path& path) {
    auto core = weak_core.lock();
    return core != nullptr && core->check_fs_path(window_label, command_name, path);
  };

  if (!commands.invoke(command_name, context, payload, sender)) {
    sender.send(Response::err("command `" + command_name + "` not found"));
  }
}

bool AppCore::check_fs_path(const std::string& window_label, const std::string& command,
                            const std::filesystem::path& path) const {
  if (!capabilities.active()) return true;
  const path::PathResolver resolver(config.product_name, config.version,
                                    detail::executable_path().parent_path());
  auto decision = capabilities.allows_path(command, window_label, path, resolver);
  return decision.value_or(true);
}

Result<void> AppCore::create_configured_windows() {
  if (config.app.windows.empty()) {
    // The fallback `main` window only makes sense with a frontend to show. An
    // application that configures neither windows nor assets -- for example one
    // that starts a local HTTP server and builds its own windows in `setup` --
    // starts without any window.
    if (assets.empty() && config.build.frontend_dist.empty() && config.build.dev_url.empty()) {
      return {};
    }
    WindowConfig fallback;
    fallback.label = "main";
    fallback.title = config.product_name;
    config.app.windows.push_back(fallback);
  }
  for (const auto& window_config : config.app.windows) {
    auto result = WebviewWindowBuilder::from_config(shared_from_this(), window_config).build();
    if (!result) return unexpected(result.error());
  }
  return {};
}

void AppCore::run_setup() {
  AppHandle app_handle = handle();
  for (const auto& plugin : plugins) {
    try {
      plugin->initialize(app_handle);
    } catch (const std::exception& error) {
      logger()->error("plugin `{}` failed to initialize: {}", plugin->name(), error.what());
    }
  }
  if (setup_hook) {
    try {
      setup_hook(app_handle);
    } catch (const std::exception& error) {
      logger()->error("setup hook failed: {}", error.what());
    }
  }
  ready = true;
}

void AppCore::request_exit(int code) {
  if (exit_requested.exchange(true)) return;
  exit_code = code;
  EventLoop::instance().exit(code);
}

// ---------------------------------------------------------------------------
// WebviewCore
// ---------------------------------------------------------------------------

WebviewCore::~WebviewCore() {
  // Platform backends dispatch the `Destroyed` window event through a raw
  // pointer to this object, and `handle_window_event` self-retains to survive
  // it. The destructor only runs once nothing owns the object any more, so that
  // event could not be delivered: detach the backends before they tear the
  // native window down. A failed `build()` ends here with the window already
  // created.
  alive = false;
  if (webview) webview->destroy();
  if (window) window->detach();
}

Window WebviewCore::window_handle() { return Window(shared_from_this()); }
Webview WebviewCore::webview_handle() { return Webview(shared_from_this()); }
WebviewWindow WebviewCore::webview_window_handle() { return WebviewWindow(shared_from_this()); }

void WebviewCore::eval(std::string js) {
  if (webview != nullptr) {
    webview->eval(js);
    return;
  }
  std::lock_guard<std::mutex> lock(mutex);
  pending_scripts.push_back(std::move(js));
}

void WebviewCore::post_json(const std::string& json) {
  if (webview != nullptr) webview->post_json(json);
}

void WebviewCore::handle_window_event(const WindowEvent& event) {
  // Platform backends call this through a raw owner pointer. Self-retain for
  // the duration of the call because unregister_webview() may drop the last
  // shared_ptr we own.
  auto keep_alive = shared_from_this();
  if (event.kind == WindowEventKind::Destroyed) {
    alive = false;
    if (webview) webview->destroy();
    if (auto core = app) {
      core->unregister_webview(label);
      bool any_left = false;
      {
        std::lock_guard<std::mutex> lock(core->mutex);
        any_left = !core->webviews.empty();
      }
      if (!any_left && core->running.load()) {
        core->request_exit(core->exit_code.load());
      }
    }
  }

  if (window_event_handler) {
    try {
      window_event_handler(event);
    } catch (const std::exception& error) {
      logger()->error("window event handler failed: {}", error.what());
    }
  }
  {
    std::vector<WindowEventHandler> handlers;
    {
      std::lock_guard<std::mutex> lock(mutex);
      handlers.reserve(extra_window_handlers.size());
      for (const auto& [id, handler] : extra_window_handlers) {
        (void)id;
        handlers.push_back(handler);
      }
    }
    for (const auto& handler : handlers) {
      try {
        handler(event);
      } catch (const std::exception& error) {
        logger()->error("window event listener failed: {}", error.what());
      }
    }
  }
  if (auto core = app) {
    Window handle = window_handle();
    for (const auto& hook : core->window_event_hooks) {
      try {
        hook(handle, event);
      } catch (const std::exception& error) {
        logger()->error("window event hook failed: {}", error.what());
      }
    }
  }
}

void WebviewCore::handle_page_load(const std::string& url, PageLoadPayload::Event event) {
  current_url = url;
  if (auto core = app) {
    if (page_load_handler || !core->page_load_hooks.empty()) {
      PageLoadPayload payload(url, event);
      Webview handle = webview_handle();
      if (page_load_handler) page_load_handler(handle, payload);
      for (const auto& hook : core->page_load_hooks) {
        try {
          hook(handle, payload);
        } catch (const std::exception& error) {
          logger()->error("page load hook failed: {}", error.what());
        }
      }
    }
  }
}

bool WebviewCore::handle_navigation(const std::string& url) {
  if (navigation_handler) {
    try {
      return navigation_handler(url);
    } catch (const std::exception& error) {
      logger()->error("navigation handler failed: {}", error.what());
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Envelopes and scripts
// ---------------------------------------------------------------------------

std::string make_response_message(std::uint32_t callback_id, const Response& response) {
  std::string message;
  message.reserve(response.body.size() + 64);
  message += "{\"type\":\"response\",\"id\":";
  message += std::to_string(callback_id);
  message += response.ok ? ",\"ok\":true,\"data\":" : ",\"ok\":false,\"data\":";
  if (response.mime == "application/json") {
    message += response.body;
  } else {
    // Binary responses are base64 encoded so `data` is always valid JSON.
    JsonWriter writer;
    writer.string(base64_encode(response.body));
    message += writer.dump();
  }
  message += '}';
  return message;
}

std::string make_event_message(const EmitArgs& args, const std::vector<std::uint32_t>& ids) {
  JsonWriter writer;
  writer.begin_object();
  writer.key("type").string("event");
  writer.key("event").string(args.event());
  writer.key("payload").raw_json(args.payload());
  writer.key("ids").begin_array();
  for (auto id : ids) writer.uinteger(id);
  writer.end_array();
  writer.end_object();
  return writer.dump();
}

std::string asset_origin(const Config& config) {
  (void)config;
  return "https://tauri.localhost/";
}

// ---------------------------------------------------------------------------
// Application UI: menu bar, tray icons and global shortcuts
// ---------------------------------------------------------------------------

std::shared_ptr<WebviewCore> AppCore::active_webview() const {
  std::lock_guard<std::mutex> lock(mutex);
  for (const auto& [label, webview] : webviews) {
    (void)label;
    if (webview && webview->alive.load()) return webview;
  }
  return nullptr;
}

void AppCore::install_app_ui() {
  std::weak_ptr<AppCore> weak = shared_from_this();
  if (!menu.empty()) {
    auto result = set_app_menu(menu, [weak](const std::string& id) {
      if (auto core = weak.lock()) core->handle_menu_click(id);
    });
    if (!result) {
      logger()->warn("failed to install the application menu: {}", result.error().message());
    } else if (!menu_visible) {
      auto visibility = set_app_menu_visible(false);
      if (!visibility) {
        logger()->warn("failed to hide the application menu: {}", visibility.error().message());
      }
    }
  }

  for (const auto& options : tray_options) {
    TrayCreateOptions create;
    create.id = options.id;
    create.tooltip = options.tooltip;
    create.icon = options.icon;
    create.menu = options.menu;
    auto result = create_tray(
        create,
        [weak](const std::string& id) {
          if (auto core = weak.lock()) core->handle_menu_click(id);
        },
        [weak](int kind, double x, double y) {
          if (auto core = weak.lock()) core->handle_tray_click(kind, x, y);
        });
    if (!result) {
      logger()->warn("failed to create tray icon `{}`: {}", options.id, result.error().message());
    }
  }

  for (const auto& [accelerator, handler] : global_shortcuts) {
    auto result = register_global_shortcut(accelerator, handler);
    if (!result) {
      logger()->warn("failed to register global shortcut `{}`: {}", accelerator,
                     result.error().message());
    }
  }
}

void AppCore::handle_menu_click(const std::string& id, const std::string& window_label) {
  if (id == "quit") {
    request_exit(0);
  } else if (id == "close" || id == "minimize") {
    if (auto webview = active_webview()) {
      if (id == "close") {
        webview->window->request_close();
      } else {
        webview->window->set_minimized(true);
      }
    }
  } else if (id == "undo" || id == "redo" || id == "cut" || id == "copy" || id == "paste" ||
             id == "select_all") {
    if (auto webview = active_webview()) {
      const std::string command = id == "select_all" ? "selectAll" : id;
      webview->eval("document.execCommand('" + command + "')");
    }
  }

  AppHandle handle = this->handle();
  if (menu_event_hook) {
    try {
      menu_event_hook(handle, id);
    } catch (const std::exception& error) {
      logger()->error("menu event handler failed: {}", error.what());
    }
  }

  JsonWriter writer;
  writer.begin_object();
  writer.key("id").string(id);
  writer.key("source").string("menu");
  if (!window_label.empty()) writer.key("window").string(window_label);
  writer.end_object();
  try {
    emit_event(EmitArgs("menu", writer.dump()), EventTarget::any());
  } catch (const std::exception& error) {
    logger()->error("menu event listener failed: {}", error.what());
  }
}

void AppCore::handle_tray_click(int kind, double x, double y) {
  TrayIconEvent event;
  switch (kind) {
    case 1: event.kind = TrayIconEvent::Kind::DoubleClick; break;
    case 2: event.kind = TrayIconEvent::Kind::RightClick; break;
    case 3: event.kind = TrayIconEvent::Kind::Enter; break;
    case 4: event.kind = TrayIconEvent::Kind::Move; break;
    case 5: event.kind = TrayIconEvent::Kind::Leave; break;
    default: event.kind = TrayIconEvent::Kind::Click; break;
  }
  event.x = x;
  event.y = y;

  AppHandle handle = this->handle();
  if (tray_event_hook) {
    try {
      tray_event_hook(handle, event);
    } catch (const std::exception& error) {
      logger()->error("tray event handler failed: {}", error.what());
    }
  }

  const char* kind_name = "click";
  switch (event.kind) {
    case TrayIconEvent::Kind::DoubleClick: kind_name = "double-click"; break;
    case TrayIconEvent::Kind::RightClick: kind_name = "right-click"; break;
    case TrayIconEvent::Kind::Enter: kind_name = "enter"; break;
    case TrayIconEvent::Kind::Move: kind_name = "move"; break;
    case TrayIconEvent::Kind::Leave: kind_name = "leave"; break;
    default: break;
  }
  JsonWriter writer;
  writer.begin_object();
  writer.key("kind").string(kind_name);
  writer.key("x").real(x);
  writer.key("y").real(y);
  writer.end_object();
  try {
    emit_event(EmitArgs("tray", writer.dump()), EventTarget::any());
  } catch (const std::exception& error) {
    logger()->error("tray event listener failed: {}", error.what());
  }
}
}  // namespace tauri::detail
