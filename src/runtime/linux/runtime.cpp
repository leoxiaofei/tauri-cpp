// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Linux backend: GTK3 main loop, GtkWindow and WebKitGTK web view.

#include "runtime.hpp"

#include <curl/curl.h>
#include <gtk/gtk.h>
#include <jsc/jsc.h>
#include <spawn.h>
#include <spdlog/spdlog.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <webkit2/webkit2.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "../../core/internal.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"
#include "ui.hpp"

extern char** environ;

namespace tauri::detail {
namespace {

std::string from_cstr(const char* text) {
  return text != nullptr ? std::string(text) : std::string();
}

std::string make_receive_script(const std::string& json) {
  tauri::JsonWriter writer;
  writer.string(json);
  std::string script = "window.__TAURI_INTERNALS__.receiveJson(";
  script += writer.dump();
  script += ");";
  return script;
}

}  // namespace

// ---------------------------------------------------------------------------
// Platform helpers
// ---------------------------------------------------------------------------

std::filesystem::path executable_path() {
  std::error_code error;
  const auto resolved = std::filesystem::read_symlink("/proc/self/exe", error);
  if (!error) return resolved;
  return std::filesystem::current_path();
}

void restart_process() {
  const auto executable = executable_path();
  if (executable.empty()) return;
  const std::string path = executable.string();
  char* argv[] = {const_cast<char*>(path.c_str()), nullptr};
  pid_t pid = 0;
  posix_spawn(&pid, path.c_str(), nullptr, nullptr, argv, environ);
}

const char* default_asset_origin() { return "tauri://localhost/"; }

// ---------------------------------------------------------------------------
// EventLoop
// ---------------------------------------------------------------------------

EventLoop& EventLoop::instance() {
  static EventLoop loop;
  return loop;
}

Result<void> EventLoop::init() {
  if (initialized_) return {};
  if (!gtk_init_check(nullptr, nullptr)) {
    return unexpected(Error::runtime(
        "cannot open a display; set DISPLAY (or run under xvfb-run) for the GUI runtime"));
  }
  main_thread_ = std::this_thread::get_id();
  initialized_ = true;
  return {};
}

int EventLoop::run() {
  gtk_main();
  quitting_ = true;
  return exit_code_;
}

bool EventLoop::run_iteration() {
  while (gtk_events_pending()) {
    gtk_main_iteration_do(FALSE);
  }
  return !quitting_;
}

void EventLoop::post(std::function<void()> task) {
  if (!task) return;
  auto* holder = new std::function<void()>(std::move(task));
  g_idle_add(
      [](gpointer data) -> gboolean {
        auto* function = static_cast<std::function<void()>*>(data);
        try {
          (*function)();
        } catch (const std::exception& error) {
          tauri::logger()->error("main thread task failed: {}", error.what());
        }
        delete function;
        return G_SOURCE_REMOVE;
      },
      holder);
}

bool EventLoop::is_main_thread() const { return std::this_thread::get_id() == main_thread_; }

void EventLoop::exit(int code) {
  exit_code_ = code;
  quitting_ = true;
  g_idle_add(
      [](gpointer) -> gboolean {
        gtk_main_quit();
        return G_SOURCE_REMOVE;
      },
      nullptr);
}

// ---------------------------------------------------------------------------
// WindowImpl
// ---------------------------------------------------------------------------

class WindowImpl::Impl {
 public:
  GtkWidget* window = nullptr;
  GtkWidget* box = nullptr;
  WindowImpl* self = nullptr;
  WebviewCore* owner = nullptr;
  Theme theme = Theme::Auto;
  bool resizable = true;
  bool decorated = true;
  bool always_on_top = false;
  bool fullscreen = false;
  bool closing = false;
  bool destroyed = false;
  gulong configure_handler = 0;
  gulong destroy_handler = 0;
  gulong delete_handler = 0;
  gulong focus_in_handler = 0;
  gulong focus_out_handler = 0;
};

WindowImpl::WindowImpl() : impl_(std::make_unique<Impl>()) {}
WindowImpl::~WindowImpl() { destroy(); }

namespace {

gboolean on_delete_event(GtkWidget* widget, GdkEvent* event, gpointer data) {
  (void)widget;
  (void)event;
  auto* self = static_cast<WindowImpl*>(data);
  return self != nullptr && self->should_close() ? FALSE : TRUE;
}

void on_destroy(GtkWidget* widget, gpointer data) {
  (void)widget;
  auto* self = static_cast<WindowImpl*>(data);
  if (self != nullptr) self->notify_closing();
}

gboolean on_configure(GtkWidget* widget, GdkEventConfigure* event, gpointer data) {
  (void)widget;
  (void)event;
  auto* self = static_cast<WindowImpl*>(data);
  if (self != nullptr) {
    self->notify_resized();
    self->notify_moved();
  }
  return FALSE;
}

gboolean on_focus_in(GtkWidget* widget, GdkEventFocus* event, gpointer data) {
  (void)widget;
  (void)event;
  auto* self = static_cast<WindowImpl*>(data);
  if (self != nullptr) self->notify_focus(true);
  return FALSE;
}

gboolean on_focus_out(GtkWidget* widget, GdkEventFocus* event, gpointer data) {
  (void)widget;
  (void)event;
  auto* self = static_cast<WindowImpl*>(data);
  if (self != nullptr) self->notify_focus(false);
  return FALSE;
}

}  // namespace

Result<void> WindowImpl::create(WebviewCore* owner, const WindowOptions& options) {
  if (impl_->window != nullptr) {
    return unexpected(Error::window("the window was already created"));
  }
  if (!gtk_init_check(nullptr, nullptr)) {
    return unexpected(Error::runtime("cannot open a display"));
  }

  owner_ = owner;
  impl_->owner = owner;
  impl_->self = this;
  impl_->theme = options.theme;
  impl_->resizable = options.resizable;
  impl_->decorated = options.decorations;
  impl_->always_on_top = options.always_on_top;

  GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  impl_->window = window;
  impl_->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_container_add(GTK_CONTAINER(window), impl_->box);
  gtk_widget_show(impl_->box);
  gtk_window_set_title(GTK_WINDOW(window), options.title.c_str());
  gtk_window_set_default_size(GTK_WINDOW(window), options.width, options.height);
  gtk_window_set_resizable(GTK_WINDOW(window), options.resizable ? TRUE : FALSE);
  gtk_window_set_decorated(GTK_WINDOW(window), options.decorations ? TRUE : FALSE);
  gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), options.skip_taskbar ? TRUE : FALSE);
  gtk_window_set_keep_above(GTK_WINDOW(window), options.always_on_top ? TRUE : FALSE);

  if (options.min_width > 0 || options.min_height > 0) {
    GdkGeometry geometry{};
    geometry.min_width = options.min_width;
    geometry.min_height = options.min_height;
    if (options.max_width > 0 && options.max_height > 0) {
      gtk_window_set_geometry_hints(
          GTK_WINDOW(window), nullptr, &geometry,
          static_cast<GdkWindowHints>(GDK_HINT_MIN_SIZE | GDK_HINT_MAX_SIZE));
    } else {
      gtk_window_set_geometry_hints(GTK_WINDOW(window), nullptr, &geometry, GDK_HINT_MIN_SIZE);
    }
  }

  impl_->delete_handler =
      g_signal_connect(window, "delete-event", G_CALLBACK(on_delete_event), this);
  impl_->destroy_handler = g_signal_connect(window, "destroy", G_CALLBACK(on_destroy), this);
  impl_->configure_handler =
      g_signal_connect(window, "configure-event", G_CALLBACK(on_configure), this);
  impl_->focus_in_handler =
      g_signal_connect(window, "focus-in-event", G_CALLBACK(on_focus_in), this);
  impl_->focus_out_handler =
      g_signal_connect(window, "focus-out-event", G_CALLBACK(on_focus_out), this);

  register_window_for_ui(window, impl_->box);
  apply_menu_to_window(window, impl_->box);
  set_theme(options.theme);

  if (options.center) gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_CENTER);
  if (options.maximized) gtk_window_maximize(GTK_WINDOW(window));
  if (options.fullscreen) {
    gtk_window_fullscreen(GTK_WINDOW(window));
    impl_->fullscreen = true;
  }
  if (options.visible) {
    gtk_widget_show_all(window);
    if (options.focused) gtk_window_present(GTK_WINDOW(window));
  }
  if (!options.x.has_value() || !options.y.has_value()) {
    if (!options.center) gtk_window_set_position(GTK_WINDOW(window), GTK_WIN_POS_NONE);
  }
  set_size_limits(options.min_width, options.min_height, options.max_width, options.max_height);
  return {};
}

void WindowImpl::destroy() {
  if (impl_ == nullptr || impl_->window == nullptr) return;
  impl_->closing = true;
  unregister_window_for_ui(impl_->window);
  gtk_widget_destroy(impl_->window);
}

void* WindowImpl::content_container() const noexcept {
  return impl_ != nullptr ? static_cast<void*>(impl_->box) : nullptr;
}

void WindowImpl::force_destroy() { destroy(); }

bool WindowImpl::is_valid() const noexcept {
  return impl_ != nullptr && impl_->window != nullptr && !impl_->destroyed;
}

void* WindowImpl::native_handle() const noexcept {
  return impl_ != nullptr ? static_cast<void*>(impl_->window) : nullptr;
}

double WindowImpl::scale_factor() const noexcept {
  if (impl_ == nullptr || impl_->window == nullptr) return 1.0;
  const gint factor = gtk_widget_get_scale_factor(impl_->window);
  return factor > 0 ? static_cast<double>(factor) : 1.0;
}

void WindowImpl::set_title(const std::string& title) {
  if (!is_valid()) return;
  gtk_window_set_title(GTK_WINDOW(impl_->window), title.c_str());
}

std::string WindowImpl::title() const {
  if (!is_valid()) return {};
  return from_cstr(gtk_window_get_title(GTK_WINDOW(impl_->window)));
}

void WindowImpl::set_size(int width, int height) {
  if (!is_valid()) return;
  const double scale = scale_factor();
  gtk_window_resize(GTK_WINDOW(impl_->window), std::max(1, static_cast<int>(width / scale)),
                    std::max(1, static_cast<int>(height / scale)));
}

PhysicalSize WindowImpl::inner_size() const {
  if (!is_valid()) return {};
  const double scale = scale_factor();
  return PhysicalSize{
      static_cast<std::uint32_t>(gtk_widget_get_allocated_width(impl_->window) * scale),
      static_cast<std::uint32_t>(gtk_widget_get_allocated_height(impl_->window) * scale)};
}

PhysicalSize WindowImpl::outer_size() const {
  if (!is_valid()) return {};
  GdkWindow* gdk_window = gtk_widget_get_window(impl_->window);
  if (gdk_window == nullptr) return inner_size();
  gint width = 0;
  gint height = 0;
  gdk_window_get_geometry(gdk_window, nullptr, nullptr, &width, &height);
  const double scale = scale_factor();
  return PhysicalSize{static_cast<std::uint32_t>(width * scale),
                      static_cast<std::uint32_t>(height * scale)};
}

void WindowImpl::set_position(int x, int y) {
  if (!is_valid()) return;
  const double scale = scale_factor();
  gtk_window_move(GTK_WINDOW(impl_->window), static_cast<int>(x / scale),
                  static_cast<int>(y / scale));
}

PhysicalPosition WindowImpl::inner_position() const {
  if (!is_valid()) return {};
  GdkWindow* gdk_window = gtk_widget_get_window(impl_->window);
  if (gdk_window == nullptr) return {};
  gint x = 0;
  gint y = 0;
  gdk_window_get_origin(gdk_window, &x, &y);
  const double scale = scale_factor();
  return PhysicalPosition{static_cast<std::int32_t>(x * scale),
                          static_cast<std::int32_t>(y * scale)};
}

PhysicalPosition WindowImpl::outer_position() const {
  if (!is_valid()) return {};
  GdkWindow* gdk_window = gtk_widget_get_window(impl_->window);
  if (gdk_window == nullptr) return {};
  gint x = 0;
  gint y = 0;
  gdk_window_get_origin(gdk_window, &x, &y);
  const double scale = scale_factor();
  return PhysicalPosition{static_cast<std::int32_t>(x * scale),
                          static_cast<std::int32_t>(y * scale)};
}

void WindowImpl::set_resizable(bool resizable) {
  if (!is_valid()) return;
  gtk_window_set_resizable(GTK_WINDOW(impl_->window), resizable ? TRUE : FALSE);
  impl_->resizable = resizable;
}

bool WindowImpl::is_resizable() const { return impl_ != nullptr && impl_->resizable; }

void WindowImpl::set_decorations(bool decorations) {
  if (!is_valid()) return;
  gtk_window_set_decorated(GTK_WINDOW(impl_->window), decorations ? TRUE : FALSE);
  impl_->decorated = decorations;
}

bool WindowImpl::is_decorated() const { return impl_ != nullptr && impl_->decorated; }

void WindowImpl::set_always_on_top(bool value) {
  if (!is_valid()) return;
  gtk_window_set_keep_above(GTK_WINDOW(impl_->window), value ? TRUE : FALSE);
  impl_->always_on_top = value;
}

bool WindowImpl::is_always_on_top() const { return impl_ != nullptr && impl_->always_on_top; }

void WindowImpl::set_fullscreen(bool fullscreen) {
  if (!is_valid()) return;
  if (fullscreen) {
    gtk_window_fullscreen(GTK_WINDOW(impl_->window));
  } else {
    gtk_window_unfullscreen(GTK_WINDOW(impl_->window));
  }
  impl_->fullscreen = fullscreen;
}

bool WindowImpl::is_fullscreen() const { return impl_ != nullptr && impl_->fullscreen; }

void WindowImpl::set_maximized(bool maximized) {
  if (!is_valid()) return;
  if (maximized) {
    gtk_window_maximize(GTK_WINDOW(impl_->window));
  } else {
    gtk_window_unmaximize(GTK_WINDOW(impl_->window));
  }
}

bool WindowImpl::is_maximized() const {
  if (!is_valid()) return false;
  GdkWindow* gdk_window = gtk_widget_get_window(impl_->window);
  return gdk_window != nullptr && (gdk_window_get_state(gdk_window) & GDK_WINDOW_STATE_MAXIMIZED);
}

void WindowImpl::set_minimized(bool minimized) {
  if (!is_valid()) return;
  if (minimized) {
    gtk_window_iconify(GTK_WINDOW(impl_->window));
  } else {
    gtk_window_deiconify(GTK_WINDOW(impl_->window));
  }
}

bool WindowImpl::is_minimized() const {
  if (!is_valid()) return false;
  GdkWindow* gdk_window = gtk_widget_get_window(impl_->window);
  return gdk_window != nullptr && (gdk_window_get_state(gdk_window) & GDK_WINDOW_STATE_ICONIFIED);
}

void WindowImpl::set_visible(bool visible) {
  if (!is_valid()) return;
  if (visible) {
    gtk_widget_show_all(impl_->window);
  } else {
    gtk_widget_hide(impl_->window);
  }
}

bool WindowImpl::is_visible() const { return is_valid() && gtk_widget_get_visible(impl_->window); }

void WindowImpl::set_focus() {
  if (!is_valid()) return;
  gtk_window_present(GTK_WINDOW(impl_->window));
}

void WindowImpl::set_skip_taskbar(bool skip) {
  if (!is_valid()) return;
  gtk_window_set_skip_taskbar_hint(GTK_WINDOW(impl_->window), skip ? TRUE : FALSE);
}

void WindowImpl::set_theme(Theme theme) {
  impl_->theme = theme;
  GtkSettings* settings = gtk_settings_get_default();
  if (settings == nullptr) return;
  if (theme == Theme::Auto) {
    g_object_set(settings, "gtk-application-prefer-dark-theme", FALSE, nullptr);
  } else {
    g_object_set(settings, "gtk-application-prefer-dark-theme", theme == Theme::Dark ? TRUE : FALSE,
                 nullptr);
  }
}

Theme WindowImpl::theme() const { return impl_ != nullptr ? impl_->theme : Theme::Auto; }

void WindowImpl::center() {
  if (!is_valid()) return;
  gtk_window_set_position(GTK_WINDOW(impl_->window), GTK_WIN_POS_CENTER);
}

void WindowImpl::start_dragging() {
  if (!is_valid()) return;
  GdkWindow* gdk_window = gtk_widget_get_window(impl_->window);
  if (gdk_window == nullptr) return;
  gtk_window_begin_move_drag(GTK_WINDOW(impl_->window), 1, 0, 0, GDK_CURRENT_TIME);
}

void WindowImpl::set_size_limits(int min_width, int min_height, int max_width, int max_height) {
  if (!is_valid()) return;
  GdkGeometry geometry{};
  GdkWindowHints hints = static_cast<GdkWindowHints>(0);
  if (min_width > 0 || min_height > 0) {
    geometry.min_width = min_width;
    geometry.min_height = min_height;
    hints = static_cast<GdkWindowHints>(hints | GDK_HINT_MIN_SIZE);
  }
  if (max_width > 0 || max_height > 0) {
    geometry.max_width = max_width;
    geometry.max_height = max_height;
    hints = static_cast<GdkWindowHints>(hints | GDK_HINT_MAX_SIZE);
  }
  if (hints != 0) {
    gtk_window_set_geometry_hints(GTK_WINDOW(impl_->window), nullptr, &geometry, hints);
  }
}

void WindowImpl::set_background_color(const std::string& color) { (void)color; }

void WindowImpl::request_close() {
  if (!is_valid()) return;
  if (!should_close()) return;
  impl_->closing = true;
  gtk_widget_destroy(impl_->window);
}

bool WindowImpl::should_close() {
  if (impl_ == nullptr) return true;
  if (impl_->closing) return true;
  CloseRequestApi api;
  WindowEvent event;
  event.kind = WindowEventKind::CloseRequested;
  event.close_api = &api;
  if (owner_ != nullptr) owner_->handle_window_event(event);
  return !api.is_prevented();
}

void WindowImpl::notify_resized() {
  if (!is_valid() || owner_ == nullptr) return;
  WindowEvent event;
  event.kind = WindowEventKind::Resized;
  event.size = inner_size();
  owner_->handle_window_event(event);
}

void WindowImpl::notify_moved() {
  if (!is_valid() || owner_ == nullptr) return;
  WindowEvent event;
  event.kind = WindowEventKind::Moved;
  event.position = outer_position();
  owner_->handle_window_event(event);
}

void WindowImpl::notify_focus(bool focused) {
  if (!is_valid() || owner_ == nullptr) return;
  WindowEvent event;
  event.kind = WindowEventKind::Focused;
  event.focused = focused;
  owner_->handle_window_event(event);
}

void WindowImpl::notify_closing() {
  if (impl_ == nullptr || impl_->destroyed) return;
  impl_->destroyed = true;
  if (impl_->window != nullptr) unregister_window_for_ui(impl_->window);
  impl_->window = nullptr;
  if (owner_ != nullptr) {
    WindowEvent event;
    event.kind = WindowEventKind::Destroyed;
    owner_->handle_window_event(event);
  }
}

void WindowImpl::set_webview_bounds() {
  // GTK lays the web view out inside the window automatically.
}

// ---------------------------------------------------------------------------
// WebViewHost
// ---------------------------------------------------------------------------

namespace {

struct SchemeRegistry {
  std::mutex mutex;
  std::unordered_map<std::string, AppCore*> apps;
  bool registered_all = false;
};

SchemeRegistry& scheme_registry() {
  static SchemeRegistry registry;
  return registry;
}

void finish_scheme_request(WebKitURISchemeRequest* request, unsigned status,
                           const std::string& mime, const std::string& body) {
  GBytes* bytes = g_bytes_new(body.data(), body.size());
  GInputStream* stream = g_memory_input_stream_new_from_bytes(bytes);
  g_bytes_unref(bytes);
  WebKitURISchemeResponse* response =
      webkit_uri_scheme_response_new(stream, static_cast<gint64>(body.size()));
  webkit_uri_scheme_response_set_content_type(response, mime.c_str());
  webkit_uri_scheme_response_set_status(response, static_cast<guint>(status),
                                        status == 200 ? "OK" : "Not Found");
  webkit_uri_scheme_request_finish_with_response(request, response);
  g_object_unref(response);
  g_object_unref(stream);
}

void scheme_request_callback(WebKitURISchemeRequest* request, gpointer user_data) {
  (void)user_data;
  const std::string scheme = from_cstr(webkit_uri_scheme_request_get_scheme(request));
  std::string path = from_cstr(webkit_uri_scheme_request_get_path(request));
  if (path.empty() || path == "/") path = "/index.html";
  path = percent_decode(path);

  AppCore* app = nullptr;
  {
    SchemeRegistry& registry = scheme_registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    auto it = registry.apps.find(scheme);
    if (it != registry.apps.end()) app = it->second;
  }
  if (app == nullptr) {
    finish_scheme_request(request, 404, "text/plain", "Not Found");
    return;
  }

  std::string body = "Not Found";
  std::string mime = "text/plain";
  unsigned status = 404;

  if (scheme == "tauri") {
    std::string relative = path;
    if (!relative.empty() && relative.front() == '/') relative.erase(0, 1);
    if (auto asset = app->assets.get(relative)) {
      status = 200;
      mime = std::string(asset->mime);
      body = std::string(asset->bytes);
    }
  } else {
    auto it = app->uri_scheme_protocols.find(scheme);
    if (it != app->uri_scheme_protocols.end()) {
      UriSchemeRequest scheme_request;
      scheme_request.uri = from_cstr(webkit_uri_scheme_request_get_uri(request));
      scheme_request.path = path;
      scheme_request.method = "GET";
      try {
        auto response = it->second(scheme_request);
        status = response.status;
        mime = response.mime;
        body = std::move(response.body);
      } catch (const std::exception& error) {
        status = 500;
        body = error.what();
      }
    }
  }
  body = apply_asset_csp(std::move(body), app->config);
  finish_scheme_request(request, status, mime, body);
}

void on_script_message(WebKitUserContentManager* manager, WebKitJavascriptResult* result,
                       gpointer user_data) {
  (void)manager;
  auto* core = static_cast<WebviewCore*>(user_data);
  if (core == nullptr || core->app == nullptr) return;
  // WebKitGTK does not expose the frame origin in this signal. Navigation is
  // already restricted by WebviewCore::handle_navigation, and core.js rejects
  // messages from non-top frames, so accept messages from the current page.
  JSCValue* value = webkit_javascript_result_get_js_value(result);
  if (value == nullptr || !jsc_value_is_string(value)) return;
  char* text = jsc_value_to_string(value);
  if (text != nullptr) {
    core->app->handle_ipc_message(core->shared_from_this(), std::string(text));
    g_free(text);
  }
}

void on_load_changed(WebKitWebView* webview, WebKitLoadEvent event, gpointer user_data) {
  auto* core = static_cast<WebviewCore*>(user_data);
  if (core == nullptr) return;
  const std::string url = from_cstr(webkit_web_view_get_uri(webview));
  if (event == WEBKIT_LOAD_STARTED) {
    core->handle_page_load(url, PageLoadPayload::Event::Started);
  } else if (event == WEBKIT_LOAD_FINISHED) {
    core->current_url = url;
    core->handle_page_load(url, PageLoadPayload::Event::Finished);
  }
}

gboolean on_decide_policy(WebKitWebView* webview, WebKitPolicyDecision* decision,
                          WebKitPolicyDecisionType type, gpointer user_data) {
  (void)webview;
  if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) return FALSE;
  auto* core = static_cast<WebviewCore*>(user_data);
  if (core == nullptr) return FALSE;
  auto* navigation = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
  WebKitURIRequest* request = webkit_navigation_policy_decision_get_request(navigation);
  const std::string url = from_cstr(webkit_uri_request_get_uri(request));
  if (!core->handle_navigation(url)) {
    webkit_policy_decision_ignore(decision);
    return TRUE;
  }
  return FALSE;
}

}  // namespace

class WebViewHost::Impl {
 public:
  GtkWidget* webview = nullptr;
  WebKitUserContentManager* manager = nullptr;
  WebviewCore* core = nullptr;
  bool ready = false;
};

WebViewHost::WebViewHost(WebviewCore* owner) : impl_(std::make_unique<Impl>()), owner_(owner) {
  impl_->core = owner;
}

WebViewHost::~WebViewHost() = default;

Result<void> WebViewHost::create(WindowImpl* parent, const WebViewOptions& options) {
  if (parent == nullptr || !parent->is_valid()) {
    return unexpected(Error::window("cannot create a webview without a window"));
  }
  if (owner_ == nullptr || owner_->app == nullptr) {
    return unexpected(Error::runtime("the application core is not available"));
  }
  GtkWidget* window = static_cast<GtkWidget*>(parent->native_handle());
  if (window == nullptr) {
    return unexpected(Error::window("the GTK window is not available"));
  }

  // Register the asset scheme and every custom protocol once per process.
  std::vector<std::string> schemes{"tauri"};
  for (const auto& [scheme, handler] : owner_->app->uri_scheme_protocols) {
    (void)handler;
    if (scheme == "tauri" || scheme == "http" || scheme == "https" || scheme == "file") continue;
    schemes.push_back(scheme);
  }
  {
    SchemeRegistry& registry = scheme_registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    if (!registry.registered_all) {
      WebKitWebContext* context = webkit_web_context_get_default();
      for (const auto& scheme : schemes) {
        registry.apps[scheme] = owner_->app.get();
        webkit_web_context_register_uri_scheme(context, scheme.c_str(), scheme_request_callback,
                                               nullptr, nullptr);
      }
      registry.registered_all = true;
    } else {
      for (const auto& scheme : schemes) registry.apps[scheme] = owner_->app.get();
    }
  }

  WebKitUserContentManager* manager = webkit_user_content_manager_new();
  webkit_user_content_manager_register_script_message_handler(manager, "tauri");
  g_signal_connect(manager, "script-message-received::tauri", G_CALLBACK(on_script_message),
                   owner_);

  GtkWidget* webview = webkit_web_view_new_with_user_content_manager(manager);
  if (webview == nullptr) {
    g_object_unref(manager);
    return unexpected(Error::webview("failed to create the WebKitGTK web view"));
  }
  impl_->webview = webview;
  impl_->manager = manager;

  WebKitSettings* settings = webkit_web_view_get_settings(WEBKIT_WEB_VIEW(webview));
  webkit_settings_set_enable_developer_extras(settings, options.devtools ? TRUE : FALSE);
  if (!options.user_agent.empty()) {
    webkit_settings_set_user_agent(settings, options.user_agent.c_str());
  }
  if (!options.additional_browser_args.empty()) {
    // WebKitGTK has no equivalent of Chromium's --flag switches; keep the
    // option for API compatibility and log it.
    logger()->debug("additional browser args ignored on WebKitGTK: {}",
                    options.additional_browser_args);
  }
  if (options.transparent) {
    GdkRGBA transparent{};
    transparent.red = 0.0;
    transparent.green = 0.0;
    transparent.blue = 0.0;
    transparent.alpha = 0.0;
    webkit_web_view_set_background_color(WEBKIT_WEB_VIEW(webview), &transparent);
  }
  if (options.zoom_factor != 1.0) {
    webkit_web_view_set_zoom_level(WEBKIT_WEB_VIEW(webview), options.zoom_factor);
  }

  g_signal_connect(webview, "load-changed", G_CALLBACK(on_load_changed), owner_);
  g_signal_connect(webview, "decide-policy", G_CALLBACK(on_decide_policy), owner_);

  gtk_container_add(GTK_CONTAINER(parent->content_container()), webview);
  gtk_widget_show(webview);
  ready_ = true;
  impl_->ready = true;
  return {};
}

void WebViewHost::destroy() {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  gtk_widget_destroy(impl_->webview);
  impl_->webview = nullptr;
  if (impl_->manager != nullptr) {
    g_object_unref(impl_->manager);
    impl_->manager = nullptr;
  }
  ready_ = false;
  impl_->ready = false;
}

void WebViewHost::set_bounds(int x, int y, int width, int height) {
  (void)x;
  (void)y;
  (void)width;
  (void)height;
  // GTK allocates the web view inside its parent automatically.
}

void WebViewHost::set_visible(bool visible) {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  if (visible) {
    gtk_widget_show(impl_->webview);
  } else {
    gtk_widget_hide(impl_->webview);
  }
}

void WebViewHost::navigate(const std::string& url) {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  webkit_web_view_load_uri(WEBKIT_WEB_VIEW(impl_->webview), url.c_str());
}

void WebViewHost::navigate_to_string(const std::string& html) {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  webkit_web_view_load_html(WEBKIT_WEB_VIEW(impl_->webview), html.c_str(), "tauri://localhost/");
}

void WebViewHost::eval(const std::string& js) {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  webkit_web_view_evaluate_javascript(WEBKIT_WEB_VIEW(impl_->webview), js.c_str(),
                                      static_cast<gssize>(js.size()), nullptr, nullptr, nullptr,
                                      nullptr, nullptr);
}

void WebViewHost::post_json(const std::string& json) { eval(make_receive_script(json)); }

void WebViewHost::reload() {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  webkit_web_view_reload(WEBKIT_WEB_VIEW(impl_->webview));
}

std::string WebViewHost::url() const {
  if (impl_ == nullptr || impl_->webview == nullptr) return {};
  return from_cstr(webkit_web_view_get_uri(WEBKIT_WEB_VIEW(impl_->webview)));
}

void WebViewHost::open_devtools() {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  WebKitWebInspector* inspector = webkit_web_view_get_inspector(WEBKIT_WEB_VIEW(impl_->webview));
  webkit_web_inspector_show(inspector);
}

void WebViewHost::close_devtools() {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  WebKitWebInspector* inspector = webkit_web_view_get_inspector(WEBKIT_WEB_VIEW(impl_->webview));
  webkit_web_inspector_close(inspector);
}

void WebViewHost::set_zoom(double factor) {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  webkit_web_view_set_zoom_level(WEBKIT_WEB_VIEW(impl_->webview), factor);
}

double WebViewHost::zoom() const {
  if (impl_ == nullptr || impl_->webview == nullptr) return 1.0;
  return webkit_web_view_get_zoom_level(WEBKIT_WEB_VIEW(impl_->webview));
}

void WebViewHost::print() {
  if (impl_ == nullptr || impl_->webview == nullptr) return;
  WebKitPrintOperation* operation = webkit_print_operation_new(WEBKIT_WEB_VIEW(impl_->webview));
  webkit_print_operation_run_dialog(operation, nullptr);
  g_object_unref(operation);
}

void WebViewHost::clear_browsing_data() {
  WebKitWebContext* context = webkit_web_context_get_default();
  webkit_web_context_clear_cache(context);
}

void WebViewHost::add_initialization_script(const std::string& script) {
  if (impl_ == nullptr || impl_->manager == nullptr) return;
  WebKitUserScript* user_script =
      webkit_user_script_new(script.c_str(), WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                             WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, nullptr, nullptr);
  webkit_user_content_manager_add_script(impl_->manager, user_script);
  webkit_user_script_unref(user_script);
}

void WebViewHost::flush_pending_scripts() {
  if (owner_ == nullptr) return;
  std::vector<std::string> scripts;
  {
    std::lock_guard<std::mutex> lock(owner_->mutex);
    scripts.swap(owner_->pending_scripts);
  }
  for (const auto& script : scripts) eval(script);
}

// ---------------------------------------------------------------------------
// Native dialogs, clipboard and shell
// ---------------------------------------------------------------------------

namespace {

void apply_file_filters(GtkFileChooser* chooser, const FileDialogOptions& options) {
  const auto filters = parse_dialog_filters(options.filters);
  if (filters.empty()) return;
  for (const auto& filter : filters) {
    GtkFileFilter* gtk_filter = gtk_file_filter_new();
    gtk_file_filter_set_name(gtk_filter, filter.name.empty() ? "Files" : filter.name.c_str());
    if (filter.extensions.empty()) {
      gtk_file_filter_add_pattern(gtk_filter, "*");
    }
    for (const auto& extension : filter.extensions) {
      const std::string pattern = "*." + extension;
      gtk_file_filter_add_pattern(gtk_filter, pattern.c_str());
    }
    gtk_file_chooser_add_filter(chooser, gtk_filter);
  }
}

std::string default_file_name(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

}  // namespace

Result<FileDialogResult> dialog_open(const FileDialogOptions& options) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("native dialogs must run on the main thread"));
  }
  const char* title = options.title.empty() ? (options.directory ? "Select Folder" : "Open File")
                                            : options.title.c_str();
  GtkWidget* dialog = gtk_file_chooser_dialog_new(
      title, nullptr,
      options.directory ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER : GTK_FILE_CHOOSER_ACTION_OPEN,
      "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
  auto* chooser = GTK_FILE_CHOOSER(dialog);
  gtk_file_chooser_set_select_multiple(chooser, options.multiple ? TRUE : FALSE);
  if (!options.default_path.empty()) {
    gtk_file_chooser_set_filename(chooser, options.default_path.c_str());
  }
  apply_file_filters(chooser, options);

  FileDialogResult result;
  if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
    if (options.multiple) {
      GSList* names = gtk_file_chooser_get_filenames(chooser);
      for (GSList* item = names; item != nullptr; item = item->next) {
        result.paths.emplace_back(static_cast<const char*>(item->data));
        g_free(item->data);
      }
      g_slist_free(names);
    } else {
      gchar* name = gtk_file_chooser_get_filename(chooser);
      if (name != nullptr) {
        result.paths.emplace_back(name);
        g_free(name);
      }
    }
  }
  gtk_widget_destroy(dialog);
  return result;
}

Result<std::string> dialog_save(const FileDialogOptions& options) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("native dialogs must run on the main thread"));
  }
  GtkWidget* dialog =
      gtk_file_chooser_dialog_new(options.title.empty() ? "Save File" : options.title.c_str(),
                                  nullptr, GTK_FILE_CHOOSER_ACTION_SAVE, "_Cancel",
                                  GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, nullptr);
  auto* chooser = GTK_FILE_CHOOSER(dialog);
  gtk_file_chooser_set_do_overwrite_confirmation(chooser, TRUE);
  if (!options.default_path.empty()) {
    gtk_file_chooser_set_current_name(chooser, default_file_name(options.default_path).c_str());
  }
  apply_file_filters(chooser, options);

  std::string result;
  if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
    gchar* name = gtk_file_chooser_get_filename(chooser);
    if (name != nullptr) {
      result = name;
      g_free(name);
    }
  }
  gtk_widget_destroy(dialog);
  return result;
}

Result<void> dialog_message(const std::string& title, const std::string& message,
                            const std::string& kind) {
  if (!EventLoop::instance().is_main_thread()) {
    return unexpected(Error::runtime("native dialogs must run on the main thread"));
  }
  GtkMessageType type = GTK_MESSAGE_INFO;
  if (kind == "warning") {
    type = GTK_MESSAGE_WARNING;
  } else if (kind == "error") {
    type = GTK_MESSAGE_ERROR;
  }
  GtkWidget* dialog = gtk_message_dialog_new(nullptr, GTK_DIALOG_MODAL, type, GTK_BUTTONS_OK, "%s",
                                             message.c_str());
  if (!title.empty()) gtk_window_set_title(GTK_WINDOW(dialog), title.c_str());
  gtk_dialog_run(GTK_DIALOG(dialog));
  gtk_widget_destroy(dialog);
  return {};
}

Result<std::string> clipboard_read_text() {
  GtkClipboard* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
  if (clipboard == nullptr) {
    return unexpected(Error::runtime("the clipboard is not available"));
  }
  gchar* text = gtk_clipboard_wait_for_text(clipboard);
  std::string result = text != nullptr ? std::string(text) : std::string();
  g_free(text);
  return result;
}

Result<void> clipboard_write_text(const std::string& text) {
  GtkClipboard* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
  if (clipboard == nullptr) {
    return unexpected(Error::runtime("the clipboard is not available"));
  }
  gtk_clipboard_set_text(clipboard, text.c_str(), -1);
  gtk_clipboard_store(clipboard);
  return {};
}

bool clipboard_has_text() {
  GtkClipboard* clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
  return clipboard != nullptr && gtk_clipboard_wait_is_text_available(clipboard) != FALSE;
}

Result<void> shell_open(const std::string& target) {
  GError* error = nullptr;
  gboolean opened = FALSE;
  if (target.find("://") != std::string::npos) {
    opened = gtk_show_uri_on_window(nullptr, target.c_str(), GDK_CURRENT_TIME, &error);
  } else {
    gchar* uri = g_filename_to_uri(target.c_str(), nullptr, &error);
    if (uri != nullptr) {
      opened = gtk_show_uri_on_window(nullptr, uri, GDK_CURRENT_TIME, &error);
      g_free(uri);
    }
  }
  if (opened == FALSE) {
    const std::string reason = error != nullptr ? error->message : "unknown error";
    if (error != nullptr) g_error_free(error);
    return unexpected(Error::io("failed to open `" + target + "`: " + reason));
  }
  return {};
}
// ---------------------------------------------------------------------------
// HTTP (libcurl) and update package launch
// ---------------------------------------------------------------------------

namespace {

std::once_flag& curl_once_flag() {
  static std::once_flag flag;
  return flag;
}

struct CurlRequest {
  CURL* handle = nullptr;
  curl_slist* headers = nullptr;

  ~CurlRequest() {
    if (headers != nullptr) curl_slist_free_all(headers);
    if (handle != nullptr) curl_easy_cleanup(handle);
  }
};

Result<CurlRequest> make_curl_request(const std::string& url,
                                      const std::vector<std::string>& headers) {
  std::call_once(curl_once_flag(), [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  CurlRequest request;
  request.handle = curl_easy_init();
  if (request.handle == nullptr) {
    return unexpected(Error::io("failed to initialize libcurl"));
  }
  curl_easy_setopt(request.handle, CURLOPT_URL, url.c_str());
  curl_easy_setopt(request.handle, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(request.handle, CURLOPT_TIMEOUT, 70L);
  curl_easy_setopt(request.handle, CURLOPT_USERAGENT, "tauri-cpp/0.1");
  curl_easy_setopt(request.handle, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(request.handle, CURLOPT_SSL_VERIFYHOST, 2L);
  for (const auto& header : headers) {
    request.headers = curl_slist_append(request.headers, header.c_str());
  }
  if (request.headers != nullptr) {
    curl_easy_setopt(request.handle, CURLOPT_HTTPHEADER, request.headers);
  }
  return request;
}

std::string curl_error(CURLcode code) { return curl_easy_strerror(code); }

std::size_t write_to_string(char* data, std::size_t size, std::size_t count, void* userdata) {
  auto* output = static_cast<std::string*>(userdata);
  output->append(data, size * count);
  return size * count;
}

std::size_t write_to_file(char* data, std::size_t size, std::size_t count, void* userdata) {
  auto* output = static_cast<std::FILE*>(userdata);
  return std::fwrite(data, size, count, output) * size;
}

}  // namespace

Result<HttpResponse> platform_http_get(const std::string& url,
                                       const std::vector<std::string>& headers) {
  auto request = make_curl_request(url, headers);
  if (!request) return unexpected(request.error());
  std::string body;
  curl_easy_setopt(request->handle, CURLOPT_WRITEFUNCTION, write_to_string);
  curl_easy_setopt(request->handle, CURLOPT_WRITEDATA, &body);
  const CURLcode code = curl_easy_perform(request->handle);
  if (code != CURLE_OK) {
    return unexpected(Error::io("HTTP request failed for `" + url + "`: " + curl_error(code)));
  }
  long status = 0;
  curl_easy_getinfo(request->handle, CURLINFO_RESPONSE_CODE, &status);
  HttpResponse response;
  response.status = status;
  response.body = std::move(body);
  return response;
}

Result<void> platform_http_download(const std::string& url,
                                    const std::filesystem::path& destination) {
  auto request = make_curl_request(url, {});
  if (!request) return unexpected(request.error());
  std::FILE* file = std::fopen(destination.string().c_str(), "wb");
  if (file == nullptr) {
    return unexpected(Error::io("cannot write `" + destination.string() + "`"));
  }
  curl_easy_setopt(request->handle, CURLOPT_WRITEFUNCTION, write_to_file);
  curl_easy_setopt(request->handle, CURLOPT_WRITEDATA, file);
  const CURLcode code = curl_easy_perform(request->handle);
  std::fclose(file);
  if (code != CURLE_OK) {
    std::filesystem::remove(destination);
    return unexpected(Error::io("download failed for `" + url + "`: " + curl_error(code)));
  }
  long status = 0;
  curl_easy_getinfo(request->handle, CURLINFO_RESPONSE_CODE, &status);
  if (status < 200 || status >= 300) {
    std::filesystem::remove(destination);
    return unexpected(Error::io("HTTP " + std::to_string(status) + " for `" + url + "`"));
  }
  return {};
}

Result<void> install_update_package(const std::filesystem::path& package) {
  const std::string path = package.string();
  chmod(path.c_str(), S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH);
  char* argv[] = {const_cast<char*>("xdg-open"), const_cast<char*>(path.c_str()), nullptr};
  GError* error = nullptr;
  const gboolean spawned =
      g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, &error);
  if (!spawned) {
    const std::string message = error != nullptr ? error->message : "xdg-open failed";
    if (error != nullptr) g_error_free(error);
    return unexpected(Error::io("failed to launch the update package: " + message));
  }
  return {};
}
}  // namespace tauri::detail
