// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Builder, App, AppHandle and Context.

#include "tauri/app.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <random>
#include <utility>

#include <spdlog/spdlog.h>
#include "core/internal.hpp"
#include "core/strings.hpp"

#include "runtime/win32/runtime.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"

namespace tauri {
namespace {

std::string generate_invoke_key() {
  std::random_device device;
  std::mt19937_64 generator(device());
  static const char kHex[] = "0123456789abcdef";
  std::string key;
  key.reserve(32);
  for (int i = 0; i < 32; ++i) key.push_back(kHex[generator() & 0xF]);
  return key;
}

std::filesystem::path executable_directory() {
  wchar_t buffer[MAX_PATH * 2]{};
  const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH * 2);
  if (length == 0) return std::filesystem::current_path();
  return std::filesystem::path(std::wstring(buffer, length)).parent_path();
}

}  // namespace

namespace detail {

StateManager& state_manager_of(const AppHandle& app) {
  static StateManager fallback;
  if (!app.core()) return fallback;
  return app.core()->state;
}

}  // namespace detail

// ---------------------------------------------------------------------------
// Context
// ---------------------------------------------------------------------------

Context Context::from_config(Config config) {
  Context context;
  context.package_info_.name = config.product_name;
  context.package_info_.version = config.version;
  context.package_info_.description = config.bundle.short_description;
  context.package_info_.authors = config.bundle.publisher;
  context.config_ = std::move(config);
  return context;
}

Result<Context> Context::from_config_file(const std::filesystem::path& path) {
  auto config = Config::from_file(path);
  if (!config) return unexpected(config.error());
  Context context = from_config(std::move(*config));
  // Frontend assets live next to the configuration when `frontendDist` is set.
  if (!context.config_.build.frontend_dist.empty()) {
    std::filesystem::path dist = path.parent_path() / context.config_.build.frontend_dist;
    std::error_code error;
    if (std::filesystem::exists(dist, error)) {
      auto resolver = AssetResolver::from_directory(dist);
      if (resolver) context.assets_ = std::move(*resolver);
    }
  }
  return context;
}

Result<Context> Context::from_json(std::string_view json) {
  auto config = Config::parse(json);
  if (!config) return unexpected(config.error());
  return from_config(std::move(*config));
}

Context& Context::set_asset_resolver(AssetResolver resolver) {
  assets_ = std::move(resolver);
  return *this;
}

Result<Context> Context::set_assets_directory(const std::filesystem::path& directory) {
  auto resolver = AssetResolver::from_directory(directory);
  if (!resolver) return unexpected(resolver.error());
  assets_ = std::move(*resolver);
  return *this;
}

// ---------------------------------------------------------------------------
// Builder
// ---------------------------------------------------------------------------

struct Builder::Impl {
  CommandRegistry commands;
  std::vector<std::string> extra_scripts;
  std::function<void(AppHandle&)> setup;
  std::vector<WindowEventHook> window_event_hooks;
  std::vector<PageLoadHook> page_load_hooks;
  std::vector<PluginRef> plugins;
  std::vector<std::pair<std::string, UriSchemeHandler>> uri_schemes;
  std::vector<std::function<void(StateManager&)>> state_initializers;
  std::string log_level = "info";
};

Builder::Builder() : impl_(std::make_unique<Impl>()) {}
Builder::~Builder() = default;
Builder::Builder(Builder&&) noexcept = default;
Builder& Builder::operator=(Builder&&) noexcept = default;

Builder& Builder::invoke_handler(CommandRegistry registry) {
  for (const auto& [name, invoker] : registry.entries()) {
    impl_->commands.insert(name, invoker);
  }
  return *this;
}

Builder& Builder::append_invoke_initialization_script(std::string script) {
  impl_->extra_scripts.push_back(std::move(script));
  return *this;
}

Builder& Builder::setup(std::function<void(AppHandle&)> hook) {
  impl_->setup = std::move(hook);
  return *this;
}

Builder& Builder::on_window_event(WindowEventHook hook) {
  impl_->window_event_hooks.push_back(std::move(hook));
  return *this;
}

Builder& Builder::on_page_load(PageLoadHook hook) {
  impl_->page_load_hooks.push_back(std::move(hook));
  return *this;
}

Builder& Builder::plugin(PluginRef plugin) {
  if (plugin) impl_->plugins.push_back(std::move(plugin));
  return *this;
}

Builder& Builder::register_uri_scheme_protocol(std::string scheme, UriSchemeHandler handler) {
  impl_->uri_schemes.emplace_back(std::move(scheme), std::move(handler));
  return *this;
}

Builder& Builder::log_level(std::string level) {
  impl_->log_level = std::move(level);
  return *this;
}

void Builder::add_state_initializer(std::function<void(StateManager&)> initializer) {
  impl_->state_initializers.push_back(std::move(initializer));
}

Result<App> Builder::build(const Context& context) {
  init_logger(impl_->log_level);

  auto loop = detail::EventLoop::instance().init();
  if (!loop) return unexpected(loop.error());

  async_runtime::start();
  async_runtime::set_main_thread_executor(
      [](std::function<void()> task) { detail::EventLoop::instance().post(std::move(task)); });

  auto core = std::make_shared<detail::AppCore>();
  core->config = context.config();
  core->package_info = context.package_info();
  core->assets = context.assets();
  core->invoke_key = generate_invoke_key();
  core->plugins = impl_->plugins;
  core->window_event_hooks = impl_->window_event_hooks;
  core->page_load_hooks = impl_->page_load_hooks;
  core->setup_hook = impl_->setup;
  for (auto& [scheme, handler] : impl_->uri_schemes) {
    core->uri_scheme_protocols.emplace(std::move(scheme), std::move(handler));
  }
  if (core->assets.empty()) {
    auto resolver = AssetResolver::from_directory(executable_directory() / "frontend");
    if (resolver) core->assets = std::move(*resolver);
  }

  for (auto& initializer : impl_->state_initializers) {
    initializer(core->state);
  }

  // User commands first, then plugin commands (prefixed).
  for (const auto& [name, invoker] : impl_->commands.entries()) {
    core->commands.insert(name, invoker);
  }
  for (const auto& plugin : core->plugins) {
    auto plugin_commands = plugin->commands();
    const std::string prefix = "plugin:" + plugin->name() + "|";
    for (const auto& [name, invoker] : plugin_commands.entries()) {
      std::string full_name =
          name.find('|') == std::string_view::npos ? prefix + std::string(name) : std::string(name);
      core->commands.insert(full_name, invoker);
    }
  }

  core->install_default_scripts();
  for (const auto& plugin : core->plugins) {
    const auto script = plugin->initialization_script();
    if (!script.empty()) core->initialization_scripts.push_back(script);
  }
  for (const auto& script : impl_->extra_scripts) {
    core->initialization_scripts.push_back(script);
  }

  auto windows = core->create_configured_windows();
  if (!windows) return unexpected(windows.error());

  core->run_setup();
  logger()->info("tauri-cpp {} ready ({} window(s))", core->tauri_version,
                 core->config.app.windows.size());

  return App(std::move(core));
}

Result<void> Builder::run(const Context& context) {
  auto app = build(context);
  if (!app) return unexpected(app.error());
  return app->run();
}

// ---------------------------------------------------------------------------
// App
// ---------------------------------------------------------------------------

Result<void> App::run() {
  if (!core_) return unexpected(Error::runtime("invalid application"));
  core_->running = true;
  auto& loop = detail::EventLoop::instance();
  loop.run();
  core_->running = false;
  async_runtime::shutdown();
  return {};
}

Result<void> App::run_iteration() {
  if (!core_) return unexpected(Error::runtime("invalid application"));
  core_->running = true;
  detail::EventLoop::instance().run_iteration();
  return {};
}

void App::exit(int exit_code) {
  if (core_) core_->request_exit(exit_code);
}

int App::exit_code() const { return core_ ? core_->exit_code.load() : 0; }

// ---------------------------------------------------------------------------
// AppHandle
// ---------------------------------------------------------------------------

WebviewWindow AppHandle::get_webview_window(std::string_view label) const {
  if (!core_) return WebviewWindow{};
  auto webview = core_->get_webview(label);
  if (!webview) return WebviewWindow{};
  return WebviewWindow(std::move(webview));
}

std::vector<WebviewWindow> AppHandle::webview_windows() const {
  std::vector<WebviewWindow> windows;
  if (!core_) return windows;
  std::lock_guard<std::mutex> lock(core_->mutex);
  windows.reserve(core_->webviews.size());
  for (const auto& [label, webview] : core_->webviews) {
    (void)label;
    windows.emplace_back(webview);
  }
  return windows;
}

void AppHandle::emit_json(std::string_view event, std::string payload_json) const {
  if (core_)
    core_->emit_event(EmitArgs(std::string(event), std::move(payload_json)), EventTarget::any());
}

void AppHandle::emit_to_json(const EventTarget& target, std::string_view event,
                             std::string payload_json) const {
  if (core_) {
    core_->emit_event(EmitArgs(std::string(event), std::move(payload_json)), target);
  }
}

EventId AppHandle::listen(std::string_view event, EventHandler handler) const {
  if (!core_) return 0;
  return core_->listeners.listen(std::string(event), std::move(handler));
}

EventId AppHandle::once(std::string_view event, EventHandler handler) const {
  if (!core_) return 0;
  return core_->listeners.listen(std::string(event), std::move(handler), EventTarget::any(), true);
}

void AppHandle::unlisten(EventId id) const {
  if (core_) core_->listeners.unlisten(id);
}

void AppHandle::plugin(PluginRef plugin) const {
  if (!core_ || !plugin) return;
  AppHandle handle = *this;
  plugin->initialize(handle);
  auto commands = plugin->commands();
  const std::string prefix = "plugin:" + plugin->name() + "|";
  for (const auto& [name, invoker] : commands.entries()) {
    std::string full_name =
        name.find('|') == std::string_view::npos ? prefix + std::string(name) : std::string(name);
    core_->commands.insert(full_name, invoker);
  }
  const auto script = plugin->initialization_script();
  if (!script.empty()) core_->initialization_scripts.push_back(script);
  core_->plugins.push_back(std::move(plugin));
}

void AppHandle::run_on_main_thread(std::function<void()> task) const {
  detail::EventLoop::instance().post(std::move(task));
}

void AppHandle::exit(int exit_code) const {
  if (core_) core_->request_exit(exit_code);
}

void AppHandle::restart() const {
  wchar_t module[MAX_PATH * 2]{};
  GetModuleFileNameW(nullptr, module, MAX_PATH * 2);
  std::wstring command_line = GetCommandLineW();
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (CreateProcessW(module, command_line.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP,
                     nullptr, nullptr, &startup, &process)) {
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
  }
  exit(0);
}

const Config& AppHandle::config() const {
  static const Config empty;
  return core_ ? core_->config : empty;
}

const PackageInfo& AppHandle::package_info() const {
  static const PackageInfo empty;
  return core_ ? core_->package_info : empty;
}

path::PathResolver AppHandle::path() const {
  if (!core_) return path::PathResolver{};
  return path::PathResolver(core_->config.product_name, core_->config.version,
                            executable_directory());
}

const AssetResolver& AppHandle::assets() const {
  static const AssetResolver empty;
  return core_ ? core_->assets : empty;
}

}  // namespace tauri
