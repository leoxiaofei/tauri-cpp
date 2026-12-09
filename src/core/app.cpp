// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Builder, App, AppHandle and Context.

#include "tauri/app.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <random>
#include <utility>

#include <spdlog/spdlog.h>
#include "core/internal.hpp"

#include "runtime.hpp"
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
  const auto executable = detail::executable_path();
  return executable.has_parent_path() ? executable.parent_path() : std::filesystem::current_path();
}

void log_ui_result(const char* action, const Result<void>& result) {
  if (!result) logger()->warn("failed to {}: {}", action, result.error().message());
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
  Menu menu;
  std::function<void(AppHandle&, const std::string&)> menu_event_hook;
  std::vector<TrayIconOptions> tray_options;
  std::function<void(AppHandle&, const TrayIconEvent&)> tray_event_hook;
  std::vector<std::pair<std::string, std::function<void()>>> global_shortcuts;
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

Builder& Builder::menu(Menu menu) {
  impl_->menu = std::move(menu);
  return *this;
}

Builder& Builder::on_menu_event(std::function<void(AppHandle&, const std::string&)> handler) {
  impl_->menu_event_hook = std::move(handler);
  return *this;
}

Builder& Builder::tray(TrayIconOptions options) {
  impl_->tray_options.push_back(std::move(options));
  return *this;
}

Builder& Builder::on_tray_icon_event(
    std::function<void(AppHandle&, const TrayIconEvent&)> handler) {
  impl_->tray_event_hook = std::move(handler);
  return *this;
}

Builder& Builder::global_shortcut(std::string accelerator, std::function<void()> handler) {
  impl_->global_shortcuts.emplace_back(std::move(accelerator), std::move(handler));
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
  core->capabilities = CapabilitySet::from_config(core->config);
  core->package_info = context.package_info();
  core->assets = context.assets();
  core->invoke_key = generate_invoke_key();
  core->plugins = impl_->plugins;
  core->window_event_hooks = impl_->window_event_hooks;
  core->page_load_hooks = impl_->page_load_hooks;
  core->setup_hook = impl_->setup;
  core->menu = impl_->menu;
  core->menu_event_hook = impl_->menu_event_hook;
  core->tray_options = impl_->tray_options;
  core->tray_event_hook = impl_->tray_event_hook;
  core->global_shortcuts = impl_->global_shortcuts;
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

  core->install_app_ui();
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
  if (!script.empty()) {
    core_->initialization_scripts.push_back(script);
    std::vector<std::shared_ptr<detail::WebviewCore>> existing;
    {
      std::lock_guard<std::mutex> lock(core_->mutex);
      for (const auto& [label, webview] : core_->webviews) {
        (void)label;
        if (webview) existing.push_back(webview);
      }
    }
    for (const auto& webview : existing) {
      async_runtime::run_on_main_thread([webview, script] { webview->eval(script); });
    }
  }
  core_->plugins.push_back(std::move(plugin));
}

void AppHandle::run_on_main_thread(std::function<void()> task) const {
  detail::EventLoop::instance().post(std::move(task));
}

void AppHandle::exit(int exit_code) const {
  if (core_) core_->request_exit(exit_code);
}

void AppHandle::restart() const {
  detail::restart_process();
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

// ---------------------------------------------------------------------------
// Menus, tray icons and global shortcuts
// ---------------------------------------------------------------------------

void AppHandle::set_menu(Menu menu) const {
  if (!core_) return;
  core_->menu = std::move(menu);
  auto core = core_;
  async_runtime::run_on_main_thread([core]() {
    if (core->menu.empty()) {
      log_ui_result("remove the application menu", detail::remove_app_menu());
      return;
    }
    std::weak_ptr<detail::AppCore> weak = core;
    auto result = detail::set_app_menu(core->menu, [weak](const std::string& id) {
      if (auto locked = weak.lock()) locked->handle_menu_click(id);
    });
    if (!result) {
      logger()->warn("failed to install the application menu: {}", result.error().message());
    }
    if (!core->menu_visible) {
      log_ui_result("hide the application menu", detail::set_app_menu_visible(false));
    }
  });
}

void AppHandle::remove_menu() const {
  if (!core_) return;
  core_->menu = Menu();
  auto core = core_;
  async_runtime::run_on_main_thread(
      [core]() { log_ui_result("remove the application menu", detail::remove_app_menu()); });
}

void AppHandle::show_menu() const {
  if (!core_) return;
  core_->menu_visible = true;
  auto core = core_;
  async_runtime::run_on_main_thread(
      [core]() { log_ui_result("show the application menu", detail::set_app_menu_visible(true)); });
}

void AppHandle::hide_menu() const {
  if (!core_) return;
  core_->menu_visible = false;
  auto core = core_;
  async_runtime::run_on_main_thread(
      [core]() { log_ui_result("hide the application menu", detail::set_app_menu_visible(false)); });
}

TrayIcon AppHandle::tray_by_id(std::string_view id) const {
  if (!core_) return {};
  for (const auto& options : core_->tray_options) {
    if (options.id == id) return TrayIcon(core_, options.id);
  }
  return {};
}

Result<void> AppHandle::register_global_shortcut(std::string accelerator,
                                                 std::function<void()> handler) const {
  if (!core_) return unexpected(Error::runtime("invalid application handle"));
  auto result = detail::register_global_shortcut(accelerator, handler);
  if (!result) return result;
  core_->global_shortcuts.emplace_back(std::move(accelerator), std::move(handler));
  return {};
}

bool AppHandle::unregister_global_shortcut(std::string_view accelerator) const {
  if (!core_) return false;
  auto result = detail::unregister_global_shortcut(std::string(accelerator));
  if (!result) return false;
  auto& shortcuts = core_->global_shortcuts;
  shortcuts.erase(
      std::remove_if(shortcuts.begin(), shortcuts.end(),
                     [accelerator](const auto& entry) { return entry.first == accelerator; }),
      shortcuts.end());
  return true;
}

void AppHandle::unregister_all_global_shortcuts() const {
  if (!core_) return;
  detail::unregister_all_global_shortcuts();
  core_->global_shortcuts.clear();
}
}  // namespace tauri
