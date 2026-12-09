// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// macOS backend: NSApplication run loop, NSWindow and WKWebView.

#include "runtime.hpp"

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <dispatch/dispatch.h>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "../../core/internal.hpp"
#include "tauri/async.hpp"
#include "tauri/log.hpp"

extern char** environ;

namespace tauri::detail {
namespace {

NSString* to_nsstring(const std::string& text) {
  NSString* result = [[NSString alloc] initWithBytes:text.data()
                                              length:text.size()
                                            encoding:NSUTF8StringEncoding];
  return result != nil ? result : @"";
}

std::string from_nsstring(NSString* text) {
  if (text == nil) return {};
  const char* utf8 = [text UTF8String];
  return utf8 != nullptr ? std::string(utf8) : std::string();
}

CGFloat screen_height() {
  NSScreen* screen = [NSScreen mainScreen];
  return screen != nil ? screen.frame.size.height : 0;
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
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> buffer(size + 1, '\0');
  if (_NSGetExecutablePath(buffer.data(), &size) != 0) return std::filesystem::current_path();
  std::error_code error;
  const auto resolved = std::filesystem::canonical(buffer.data(), error);
  if (error) return std::filesystem::path(buffer.data());
  return resolved;
}

void restart_process() {
  const auto executable = executable_path();
  if (executable.empty()) return;
  std::string path = executable.string();
  char* argv[] = {path.data(), nullptr};
  pid_t pid = 0;
  posix_spawn(&pid, path.c_str(), nullptr, nullptr, argv, environ);
}

const char* default_asset_origin() { return "tauri://localhost/"; }

}  // namespace tauri::detail

// ---------------------------------------------------------------------------
// Objective-C helpers
// ---------------------------------------------------------------------------

@interface TauriWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, assign) tauri::detail::WindowImpl* owner;
@end

@implementation TauriWindowDelegate
- (void)windowDidResize:(NSNotification*)notification {
  (void)notification;
  if (self.owner != nullptr) self.owner->notify_resized();
}
- (void)windowDidMove:(NSNotification*)notification {
  (void)notification;
  if (self.owner != nullptr) self.owner->notify_moved();
}
- (void)windowDidBecomeKey:(NSNotification*)notification {
  (void)notification;
  if (self.owner != nullptr) self.owner->notify_focus(true);
}
- (void)windowDidResignKey:(NSNotification*)notification {
  (void)notification;
  if (self.owner != nullptr) self.owner->notify_focus(false);
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
  (void)sender;
  return self.owner != nullptr ? (self.owner->should_close() ? YES : NO) : YES;
}
- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  if (self.owner != nullptr) self.owner->notify_closing();
}
@end

@interface TauriAppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation TauriAppDelegate
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
  (void)sender;
  return YES;
}
@end

@interface TauriMessageHandler : NSObject <WKScriptMessageHandler>
@property(nonatomic, assign) tauri::detail::WebviewCore* core;
@end

@implementation TauriMessageHandler
- (void)userContentController:(WKUserContentController*)controller
      didReceiveScriptMessage:(WKScriptMessage*)message {
  (void)controller;
  if (self.core == nullptr || self.core->app == nullptr) return;
  NSString* page_url = message.webView.URL.absoluteString;
  const std::string origin = tauri::detail::from_nsstring(page_url);
  if (!tauri::detail::is_same_origin(origin, self.core->current_url) &&
      !tauri::detail::is_trusted_ipc_origin(origin, self.core->app->config,
                                            self.core->app->uri_scheme_protocols)) {
    return;
  }
  if (![message.body isKindOfClass:[NSString class]]) return;
  auto* body = (NSString*)message.body;
  const std::string text = tauri::detail::from_nsstring(body);
  if (self.core->app == nullptr) return;
  self.core->app->handle_ipc_message(self.core->shared_from_this(), text);
}
@end

@interface TauriNavigationDelegate : NSObject <WKNavigationDelegate>
@property(nonatomic, assign) tauri::detail::WebviewCore* core;
@end

@implementation TauriNavigationDelegate
- (void)webView:(WKWebView*)webView didStartProvisionalNavigation:(WKNavigation*)navigation {
  (void)navigation;
  if (self.core == nullptr) return;
  const std::string url = tauri::detail::from_nsstring(webView.URL.absoluteString);
  self.core->handle_page_load(url, tauri::PageLoadPayload::Event::Started);
}
- (void)webView:(WKWebView*)webView didFinishNavigation:(WKNavigation*)navigation {
  (void)navigation;
  if (self.core == nullptr) return;
  const std::string url = tauri::detail::from_nsstring(webView.URL.absoluteString);
  self.core->current_url = url;
  self.core->handle_page_load(url, tauri::PageLoadPayload::Event::Finished);
}
- (void)webView:(WKWebView*)webView
    didFailProvisionalNavigation:(WKNavigation*)navigation
                       withError:(NSError*)error {
  (void)webView;
  (void)navigation;
  tauri::logger()->warn("navigation failed: {}",
                        tauri::detail::from_nsstring(error.localizedDescription));
}
- (void)webView:(WKWebView*)webView
    decidePolicyForNavigationAction:(WKNavigationAction*)action
                    decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
  (void)webView;
  if (self.core == nullptr) {
    decisionHandler(WKNavigationActionPolicyAllow);
    return;
  }
  const std::string url = tauri::detail::from_nsstring(action.request.URL.absoluteString);
  decisionHandler(self.core->handle_navigation(url) ? WKNavigationActionPolicyAllow
                                                    : WKNavigationActionPolicyCancel);
}
@end

@interface TauriSchemeHandler : NSObject <WKURLSchemeHandler>
@property(nonatomic, assign) tauri::detail::WebviewCore* core;
@property(nonatomic, copy) NSString* scheme;
@end

@implementation TauriSchemeHandler
- (void)webView:(WKWebView*)webView startURLSchemeTask:(id<WKURLSchemeTask>)task {
  (void)webView;
  NSURL* url = task.request.URL;
  std::string path = tauri::detail::from_nsstring(url.path);
  if (path.empty()) path = "/";
  path = tauri::percent_decode(path);
  if (path.empty() || path == "/") path = "/index.html";

  unsigned status = 404;
  std::string mime = "text/plain";
  std::string body = "Not Found";

  auto* core = self.core;
  if (core != nullptr && core->app != nullptr) {
    if ([self.scheme isEqualToString:@"tauri"]) {
      std::string relative = path;
      if (!relative.empty() && relative.front() == '/') relative.erase(0, 1);
      if (auto asset = core->app->assets.get(relative)) {
        status = 200;
        mime = std::string(asset->mime);
        body = std::string(asset->bytes);
      }
    } else {
      auto it = core->app->uri_scheme_protocols.find(tauri::detail::from_nsstring(self.scheme));
      if (it != core->app->uri_scheme_protocols.end()) {
        tauri::UriSchemeRequest request;
        request.uri = tauri::detail::from_nsstring(url.absoluteString);
        request.path = path;
        request.method = task.request.HTTPMethod != nil
                             ? tauri::detail::from_nsstring(task.request.HTTPMethod)
                             : std::string("GET");
        try {
          auto response = it->second(request);
          status = response.status;
          mime = response.mime;
          body = std::move(response.body);
        } catch (const std::exception& error) {
          status = 500;
          mime = "text/plain";
          body = error.what();
        }
      }
    }
  }

  if (core != nullptr && core->app != nullptr) {
    body = tauri::detail::apply_asset_csp(std::move(body), core->app->config);
  }
  NSData* data = [NSData dataWithBytes:body.data() length:body.size()];
  NSMutableDictionary* headers = [NSMutableDictionary dictionary];
  headers[@"Content-Type"] = tauri::detail::to_nsstring(mime);
  headers[@"Access-Control-Allow-Origin"] = @"*";
  headers[@"Cache-Control"] = @"no-cache";
  NSHTTPURLResponse* response = [[NSHTTPURLResponse alloc] initWithURL:url
                                                            statusCode:status
                                                           HTTPVersion:@"HTTP/1.1"
                                                          headerFields:headers];
  @try {
    [task didReceiveResponse:response];
    [task didReceiveData:data];
    [task didFinish];
  } @catch (NSException* exception) {
    (void)exception;
  }
}

- (void)webView:(WKWebView*)webView stopURLSchemeTask:(id<WKURLSchemeTask>)task {
  (void)webView;
  (void)task;
}
@end

namespace tauri::detail {

// ---------------------------------------------------------------------------
// EventLoop
// ---------------------------------------------------------------------------

EventLoop& EventLoop::instance() {
  static EventLoop loop;
  return loop;
}

Result<void> EventLoop::init() {
  if (initialized_) return {};
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    TauriAppDelegate* delegate = [[TauriAppDelegate alloc] init];
    NSApp.delegate = delegate;
    [NSApp finishLaunching];
  }
  initialized_ = true;
  return {};
}

int EventLoop::run() {
  @autoreleasepool {
    [NSApp run];
  }
  quitting_ = true;
  return exit_code_;
}

bool EventLoop::run_iteration() {
  if (quitting_) return false;
  @autoreleasepool {
    [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                             beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
  }
  return !quitting_;
}

void EventLoop::post(std::function<void()> task) {
  if (!task) return;
  auto holder = std::make_shared<std::function<void()>>(std::move(task));
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      try {
        (*holder)();
      } catch (const std::exception& error) {
        tauri::logger()->error("main thread task failed: {}", error.what());
      }
    }
  });
}

bool EventLoop::is_main_thread() const { return [NSThread isMainThread] ? true : false; }

void EventLoop::exit(int code) {
  exit_code_ = code;
  quitting_ = true;
  dispatch_async(dispatch_get_main_queue(), ^{
    [NSApp stop:nil];
    NSEvent* event = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                        location:NSZeroPoint
                                   modifierFlags:0
                                       timestamp:0
                                    windowNumber:0
                                         context:nil
                                         subtype:0
                                           data1:0
                                           data2:0];
    [NSApp postEvent:event atStart:YES];
  });
}

// ---------------------------------------------------------------------------
// WindowImpl
// ---------------------------------------------------------------------------

class WindowImpl::Impl {
 public:
  __strong NSWindow* window = nil;
  __strong NSView* content = nil;
  __strong TauriWindowDelegate* delegate = nil;
  WindowImpl* self = nullptr;
  WebviewCore* owner = nullptr;
  Theme theme = Theme::Auto;
  bool resizable = true;
  bool decorated = true;
  bool always_on_top = false;
  bool fullscreen = false;
  bool closing = false;
  bool destroyed = false;
  int min_width = 0;
  int min_height = 0;
  int max_width = 0;
  int max_height = 0;
};

WindowImpl::WindowImpl() : impl_(std::make_unique<Impl>()) {}
WindowImpl::~WindowImpl() { destroy(); }

Result<void> WindowImpl::create(WebviewCore* owner, const WindowOptions& options) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::window("windows must be created on the main thread"));
  }
  owner_ = owner;
  impl_->owner = owner;
  impl_->self = this;
  impl_->theme = options.theme;
  impl_->resizable = options.resizable;
  impl_->decorated = options.decorations;
  impl_->always_on_top = options.always_on_top;
  impl_->min_width = options.min_width;
  impl_->min_height = options.min_height;
  impl_->max_width = options.max_width;
  impl_->max_height = options.max_height;

  @autoreleasepool {
    NSWindowStyleMask mask = 0;
    if (options.decorations) mask |= NSWindowStyleMaskTitled;
    mask |= NSWindowStyleMaskClosable;
    if (options.minimizable) mask |= NSWindowStyleMaskMiniaturizable;
    if (options.resizable) mask |= NSWindowStyleMaskResizable;
    if (!options.decorations) mask = NSWindowStyleMaskBorderless;

    const CGFloat width = static_cast<CGFloat>(options.width);
    const CGFloat height = static_cast<CGFloat>(options.height);
    NSRect frame = NSMakeRect(0, 0, width, height);
    NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
                                                   styleMask:mask
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    window.releasedWhenClosed = NO;
    window.title = to_nsstring(options.title);

    NSView* content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
    content.wantsLayer = YES;
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    window.contentView = content;

    TauriWindowDelegate* delegate = [[TauriWindowDelegate alloc] init];
    delegate.owner = this;
    window.delegate = delegate;

    impl_->window = window;
    impl_->content = content;
    impl_->delegate = delegate;

    if (options.transparent) {
      window.opaque = NO;
      window.backgroundColor = [NSColor clearColor];
    }
    if (options.center) [window center];
    if (options.fullscreen) {
      [window toggleFullScreen:nil];
      impl_->fullscreen = true;
    }
    if (options.maximized) [window zoom:nil];
    if (options.always_on_top) [window setLevel:NSFloatingWindowLevel];

    if (options.min_width > 0 || options.min_height > 0) {
      window.contentMinSize = NSMakeSize(static_cast<CGFloat>(options.min_width),
                                         static_cast<CGFloat>(options.min_height));
    }
    if (options.max_width > 0 || options.max_height > 0) {
      window.contentMaxSize = NSMakeSize(static_cast<CGFloat>(options.max_width),
                                         static_cast<CGFloat>(options.max_height));
    }

    set_theme(options.theme);

    if (options.visible) {
      [window makeKeyAndOrderFront:nil];
      if (options.focused) [NSApp activateIgnoringOtherApps:YES];
    } else {
      [window orderOut:nil];
    }
  }
  return {};
}

void WindowImpl::destroy() {
  if (!impl_ || impl_->window == nil) return;
  impl_->closing = true;
  [impl_->window close];
}

void WindowImpl::force_destroy() {
  if (!impl_ || impl_->window == nil) return;
  impl_->closing = true;
  [impl_->window close];
}

bool WindowImpl::is_valid() const noexcept {
  return impl_ && impl_->window != nil && !impl_->destroyed;
}

void* WindowImpl::native_handle() const noexcept {
  return impl_ && impl_->window != nil ? (__bridge void*)impl_->window : nullptr;
}

double WindowImpl::scale_factor() const noexcept {
  if (!impl_ || impl_->window == nil) return 1.0;
  const CGFloat factor = impl_->window.backingScaleFactor;
  return factor > 0 ? static_cast<double>(factor) : 1.0;
}

void WindowImpl::set_title(const std::string& title) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    impl_->window.title = to_nsstring(title);
  }
}

std::string WindowImpl::title() const {
  if (!impl_ || impl_->window == nil) return {};
  @autoreleasepool {
    return from_nsstring(impl_->window.title);
  }
}

void WindowImpl::set_size(int width, int height) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    const CGFloat scale = scale_factor();
    [impl_->window setContentSize:NSMakeSize(static_cast<CGFloat>(width) / scale,
                                             static_cast<CGFloat>(height) / scale)];
  }
}

PhysicalSize WindowImpl::inner_size() const {
  if (!impl_ || impl_->window == nil) return {};
  @autoreleasepool {
    const CGFloat scale = scale_factor();
    const NSSize size = impl_->content.frame.size;
    return PhysicalSize{static_cast<std::uint32_t>(size.width * scale),
                        static_cast<std::uint32_t>(size.height * scale)};
  }
}

PhysicalSize WindowImpl::outer_size() const {
  if (!impl_ || impl_->window == nil) return {};
  @autoreleasepool {
    const CGFloat scale = scale_factor();
    const NSSize size = impl_->window.frame.size;
    return PhysicalSize{static_cast<std::uint32_t>(size.width * scale),
                        static_cast<std::uint32_t>(size.height * scale)};
  }
}

void WindowImpl::set_position(int x, int y) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    const CGFloat scale = scale_factor();
    const NSRect frame = impl_->window.frame;
    const CGFloat logical_x = static_cast<CGFloat>(x) / scale;
    const CGFloat logical_y = static_cast<CGFloat>(y) / scale;
    const CGFloat origin_y = screen_height() - logical_y - frame.size.height;
    [impl_->window setFrameOrigin:NSMakePoint(logical_x, origin_y)];
  }
}

PhysicalPosition WindowImpl::inner_position() const {
  if (!impl_ || impl_->window == nil) return {};
  @autoreleasepool {
    const CGFloat scale = scale_factor();
    const NSRect frame = impl_->window.frame;
    const NSRect content = [impl_->window contentRectForFrameRect:frame];
    const CGFloat top = screen_height() - (content.origin.y + content.size.height);
    return PhysicalPosition{static_cast<std::int32_t>(content.origin.x * scale),
                            static_cast<std::int32_t>(top * scale)};
  }
}

PhysicalPosition WindowImpl::outer_position() const {
  if (!impl_ || impl_->window == nil) return {};
  @autoreleasepool {
    const CGFloat scale = scale_factor();
    const NSRect frame = impl_->window.frame;
    const CGFloat top = screen_height() - (frame.origin.y + frame.size.height);
    return PhysicalPosition{static_cast<std::int32_t>(frame.origin.x * scale),
                            static_cast<std::int32_t>(top * scale)};
  }
}

void WindowImpl::set_resizable(bool resizable) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    NSWindowStyleMask mask = impl_->window.styleMask;
    if (resizable) {
      mask |= NSWindowStyleMaskResizable;
    } else {
      mask &= ~NSWindowStyleMaskResizable;
    }
    impl_->window.styleMask = mask;
    impl_->resizable = resizable;
  }
}

bool WindowImpl::is_resizable() const { return impl_ && impl_->resizable; }

void WindowImpl::set_decorations(bool decorations) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    NSWindowStyleMask mask = impl_->window.styleMask;
    if (decorations) {
      mask |= NSWindowStyleMaskTitled | NSWindowStyleMaskClosable;
      if (impl_->resizable) mask |= NSWindowStyleMaskResizable;
      if (mask & NSWindowStyleMaskMiniaturizable) {
      } else {
        mask |= NSWindowStyleMaskMiniaturizable;
      }
    } else {
      mask = NSWindowStyleMaskBorderless;
    }
    impl_->window.styleMask = mask;
    impl_->decorated = decorations;
  }
}

bool WindowImpl::is_decorated() const { return impl_ && impl_->decorated; }

void WindowImpl::set_always_on_top(bool value) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    [impl_->window setLevel:value ? NSFloatingWindowLevel : NSNormalWindowLevel];
  }
  impl_->always_on_top = value;
}

bool WindowImpl::is_always_on_top() const { return impl_ && impl_->always_on_top; }

void WindowImpl::set_fullscreen(bool fullscreen) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    const bool current = (impl_->window.styleMask & NSWindowStyleMaskFullScreen) != 0;
    if (current != fullscreen) [impl_->window toggleFullScreen:nil];
  }
  impl_->fullscreen = fullscreen;
}

bool WindowImpl::is_fullscreen() const {
  if (!impl_ || impl_->window == nil) return false;
  return (impl_->window.styleMask & NSWindowStyleMaskFullScreen) != 0;
}

void WindowImpl::set_maximized(bool maximized) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    if (maximized != impl_->window.isZoomed) [impl_->window zoom:nil];
  }
}

bool WindowImpl::is_maximized() const {
  return impl_ && impl_->window != nil && impl_->window.isZoomed;
}

void WindowImpl::set_minimized(bool minimized) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    if (minimized) {
      [impl_->window miniaturize:nil];
    } else {
      [impl_->window deminiaturize:nil];
    }
  }
}

bool WindowImpl::is_minimized() const {
  return impl_ && impl_->window != nil && impl_->window.isMiniaturized;
}

void WindowImpl::set_visible(bool visible) {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    if (visible) {
      [impl_->window makeKeyAndOrderFront:nil];
    } else {
      [impl_->window orderOut:nil];
    }
  }
}

bool WindowImpl::is_visible() const {
  return impl_ && impl_->window != nil && impl_->window.isVisible;
}

void WindowImpl::set_focus() {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    [NSApp activateIgnoringOtherApps:YES];
    [impl_->window makeKeyAndOrderFront:nil];
  }
}

void WindowImpl::set_skip_taskbar(bool skip) { (void)skip; }

void WindowImpl::set_theme(Theme theme) {
  if (!impl_ || impl_->window == nil) return;
  impl_->theme = theme;
  @autoreleasepool {
    switch (theme) {
      case Theme::Dark:
        impl_->window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        break;
      case Theme::Light:
        impl_->window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
        break;
      case Theme::Auto:
      default: impl_->window.appearance = nil; break;
    }
  }
}

Theme WindowImpl::theme() const { return impl_ ? impl_->theme : Theme::Auto; }

void WindowImpl::center() {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    [impl_->window center];
  }
}

void WindowImpl::start_dragging() {
  if (!impl_ || impl_->window == nil) return;
  @autoreleasepool {
    NSEvent* event = [NSApp currentEvent];
    if (event != nil) [impl_->window performWindowDragWithEvent:event];
  }
}

void WindowImpl::set_size_limits(int min_width, int min_height, int max_width, int max_height) {
  if (!impl_ || impl_->window == nil) return;
  impl_->min_width = min_width;
  impl_->min_height = min_height;
  impl_->max_width = max_width;
  impl_->max_height = max_height;
  @autoreleasepool {
    if (min_width > 0 || min_height > 0) {
      impl_->window.contentMinSize =
          NSMakeSize(static_cast<CGFloat>(min_width), static_cast<CGFloat>(min_height));
    }
    if (max_width > 0 || max_height > 0) {
      impl_->window.contentMaxSize =
          NSMakeSize(static_cast<CGFloat>(max_width), static_cast<CGFloat>(max_height));
    }
  }
}

void WindowImpl::set_background_color(const std::string& color) {
  (void)color;
  if (!impl_ || impl_->window == nil) return;
  impl_->window.backgroundColor = [NSColor clearColor];
}

void WindowImpl::request_close() {
  if (!is_valid()) return;
  if (!should_close()) return;
  impl_->closing = true;
  @autoreleasepool {
    [impl_->window close];
  }
}

bool WindowImpl::should_close() {
  if (!impl_) return true;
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
  set_webview_bounds();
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
  if (!impl_ || impl_->destroyed) return;
  impl_->destroyed = true;
  if (impl_->content != nil) {
    [impl_->content removeFromSuperview];
    impl_->content = nil;
  }
  impl_->window = nil;
  if (owner_ != nullptr) {
    WindowEvent event;
    event.kind = WindowEventKind::Destroyed;
    owner_->handle_window_event(event);
  }
}

void WindowImpl::set_webview_bounds() {
  if (impl_ == nullptr || impl_->content == nil) return;
  if (webview_ == nullptr) return;
  @autoreleasepool {
    const NSRect bounds = impl_->content.bounds;
    webview_->set_bounds(0, 0, static_cast<int>(bounds.size.width),
                         static_cast<int>(bounds.size.height));
  }
}

// ---------------------------------------------------------------------------
// WebViewHost
// ---------------------------------------------------------------------------

class WebViewHost::Impl {
 public:
  __strong WKWebView* webview = nil;
  __strong WKUserContentController* content_controller = nil;
  __strong TauriMessageHandler* message_handler = nil;
  __strong TauriNavigationDelegate* navigation_delegate = nil;
  __strong NSMutableArray<TauriSchemeHandler*>* scheme_handlers = nil;
  __strong NSView* container = nil;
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
  @autoreleasepool {
    NSWindow* window = (__bridge NSWindow*)parent->native_handle();
    NSView* content = window.contentView;
    if (content == nil) {
      return unexpected(Error::webview("the native window has no content view"));
    }
    impl_->container = content;

    WKWebViewConfiguration* configuration = [[WKWebViewConfiguration alloc] init];
    WKUserContentController* controller = [[WKUserContentController alloc] init];
    configuration.userContentController = controller;
    impl_->content_controller = controller;

    TauriMessageHandler* message_handler = [[TauriMessageHandler alloc] init];
    message_handler.core = owner_;
    [controller addScriptMessageHandler:message_handler name:@"tauri"];
    impl_->message_handler = message_handler;

    NSMutableArray<TauriSchemeHandler*>* handlers = [NSMutableArray array];
    TauriSchemeHandler* asset_handler = [[TauriSchemeHandler alloc] init];
    asset_handler.core = owner_;
    asset_handler.scheme = @"tauri";
    [configuration setURLSchemeHandler:asset_handler forURLScheme:@"tauri"];
    [handlers addObject:asset_handler];
    if (owner_ != nullptr && owner_->app != nullptr) {
      for (const auto& [scheme, handler] : owner_->app->uri_scheme_protocols) {
        (void)handler;
        NSString* name = to_nsstring(scheme);
        TauriSchemeHandler* custom = [[TauriSchemeHandler alloc] init];
        custom.core = owner_;
        custom.scheme = name;
        if (![name isEqualToString:@"tauri"] && ![name isEqualToString:@"http"] &&
            ![name isEqualToString:@"https"] && ![name isEqualToString:@"file"]) {
          [configuration setURLSchemeHandler:custom forURLScheme:name];
          [handlers addObject:custom];
        }
      }
    }
    impl_->scheme_handlers = handlers;

    WKPreferences* preferences = configuration.preferences;
    if (@available(macOS 10.15, *)) {
      if (options.devtools) [preferences setValue:@YES forKey:@"developerExtrasEnabled"];
    }

    WKWebView* webview = [[WKWebView alloc] initWithFrame:content.bounds
                                            configuration:configuration];
    webview.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    webview.wantsLayer = YES;
    if (options.transparent) {
      [webview setValue:@NO forKey:@"drawsBackground"];
      if (@available(macOS 12.0, *)) {
        webview.underPageBackgroundColor = [NSColor clearColor];
      }
    }
    if (@available(macOS 13.3, *)) {
      webview.inspectable = options.devtools ? YES : NO;
    }

    TauriNavigationDelegate* navigation = [[TauriNavigationDelegate alloc] init];
    navigation.core = owner_;
    webview.navigationDelegate = navigation;
    impl_->navigation_delegate = navigation;

    [content addSubview:webview];
    impl_->webview = webview;

    if (options.zoom_factor != 1.0) {
      if (@available(macOS 11.0, *)) webview.pageZoom = options.zoom_factor;
    }
    if (!options.user_agent.empty()) {
      webview.customUserAgent = to_nsstring(options.user_agent);
    }
  }
  ready_ = true;
  impl_->ready = true;
  return {};
}

void WebViewHost::destroy() {
  if (!impl_ || impl_->webview == nil) return;
  @autoreleasepool {
    [impl_->webview stopLoading];
    impl_->webview.navigationDelegate = nil;
    if (impl_->content_controller != nil) {
      [impl_->content_controller removeScriptMessageHandlerForName:@"tauri"];
      [impl_->content_controller removeAllUserScripts];
    }
    [impl_->webview removeFromSuperview];
    impl_->webview = nil;
  }
  ready_ = false;
  impl_->ready = false;
}

void WebViewHost::set_bounds(int x, int y, int width, int height) {
  if (!impl_ || impl_->webview == nil) return;
  @autoreleasepool {
    impl_->webview.frame = NSMakeRect(static_cast<CGFloat>(x), static_cast<CGFloat>(y),
                                      static_cast<CGFloat>(width), static_cast<CGFloat>(height));
  }
}

void WebViewHost::set_visible(bool visible) {
  if (!impl_ || impl_->webview == nil) return;
  impl_->webview.hidden = visible ? NO : YES;
}

void WebViewHost::navigate(const std::string& url) {
  if (!impl_ || impl_->webview == nil) return;
  @autoreleasepool {
    NSURL* target = [NSURL URLWithString:to_nsstring(url)];
    if (target == nil) {
      logger()->error("invalid URL: {}", url);
      return;
    }
    [impl_->webview loadRequest:[NSURLRequest requestWithURL:target]];
  }
}

void WebViewHost::navigate_to_string(const std::string& html) {
  if (!impl_ || impl_->webview == nil) return;
  @autoreleasepool {
    [impl_->webview loadHTMLString:to_nsstring(html)
                           baseURL:[NSURL URLWithString:@"tauri://localhost/"]];
  }
}

void WebViewHost::eval(const std::string& js) {
  if (!impl_ || impl_->webview == nil) return;
  @autoreleasepool {
    [impl_->webview evaluateJavaScript:to_nsstring(js)
                     completionHandler:^(id result, NSError* error) {
                       (void)result;
                       if (error != nil) {
                         logger()->debug("evaluateJavaScript failed: {}",
                                         from_nsstring(error.localizedDescription));
                       }
                     }];
  }
}

void WebViewHost::post_json(const std::string& json) { eval(make_receive_script(json)); }

void WebViewHost::reload() {
  if (!impl_ || impl_->webview == nil) return;
  @autoreleasepool {
    [impl_->webview reload];
  }
}

std::string WebViewHost::url() const {
  if (!impl_ || impl_->webview == nil) return {};
  @autoreleasepool {
    return from_nsstring(impl_->webview.URL.absoluteString);
  }
}

void WebViewHost::open_devtools() {
  if (!impl_ || impl_->webview == nil) return;
  if (@available(macOS 13.3, *)) {
    impl_->webview.inspectable = YES;
  }
  logger()->info("right-click the page and choose \"Inspect Element\" to open DevTools");
}

void WebViewHost::close_devtools() {
  if (!impl_ || impl_->webview == nil) return;
  if (@available(macOS 13.3, *)) {
    impl_->webview.inspectable = NO;
    impl_->webview.inspectable = YES;
  }
}

void WebViewHost::set_zoom(double factor) {
  if (!impl_ || impl_->webview == nil) return;
  if (@available(macOS 11.0, *)) impl_->webview.pageZoom = factor;
}

double WebViewHost::zoom() const {
  if (!impl_ || impl_->webview == nil) return 1.0;
  if (@available(macOS 11.0, *)) return impl_->webview.pageZoom;
  return 1.0;
}

void WebViewHost::print() {
  if (!impl_ || impl_->webview == nil) return;
  @autoreleasepool {
    NSPrintOperation* operation =
        [impl_->webview printOperationWithPrintInfo:[NSPrintInfo sharedPrintInfo]];
    if (operation != nil) {
      operation.showsPrintPanel = YES;
      [operation runOperation];
    }
  }
}

void WebViewHost::clear_browsing_data() {
  @autoreleasepool {
    NSSet<NSString*>* types = [WKWebsiteDataStore allWebsiteDataTypes];
    [[WKWebsiteDataStore defaultDataStore] removeDataOfTypes:types
                                               modifiedSince:[NSDate distantPast]
                                           completionHandler:^{
                                           }];
  }
}

void WebViewHost::add_initialization_script(const std::string& script) {
  if (!impl_ || impl_->content_controller == nil) return;
  @autoreleasepool {
    WKUserScript* user_script =
        [[WKUserScript alloc] initWithSource:to_nsstring(script)
                               injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                            forMainFrameOnly:NO];
    [impl_->content_controller addUserScript:user_script];
  }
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

NSArray<NSString*>* allowed_file_types(const FileDialogOptions& options) {
  NSMutableArray<NSString*>* types = [NSMutableArray array];
  for (const auto& filter : parse_dialog_filters(options.filters)) {
    for (const auto& extension : filter.extensions) {
      [types addObject:to_nsstring(extension)];
    }
  }
  return types;
}

bool main_thread() { return [NSThread isMainThread] ? true : false; }

}  // namespace

Result<FileDialogResult> dialog_open(const FileDialogOptions& options) {
  if (!main_thread()) {
    return unexpected(Error::runtime("native dialogs must run on the main thread"));
  }
  @autoreleasepool {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = options.directory ? NO : YES;
    panel.canChooseDirectories = options.directory ? YES : NO;
    panel.allowsMultipleSelection = options.multiple ? YES : NO;
    if (!options.title.empty()) panel.title = to_nsstring(options.title);
    if (!options.default_path.empty()) {
      panel.directoryURL = [NSURL fileURLWithPath:to_nsstring(options.default_path)];
    }
    NSArray<NSString*>* types = allowed_file_types(options);
    if (types.count > 0) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      panel.allowedFileTypes = types;
#pragma clang diagnostic pop
    }
    FileDialogResult result;
    if ([panel runModal] == NSModalResponseOK) {
      for (NSURL* url in panel.URLs) {
        result.paths.push_back(from_nsstring(url.path));
      }
    }
    return result;
  }
}

Result<std::string> dialog_save(const FileDialogOptions& options) {
  if (!main_thread()) {
    return unexpected(Error::runtime("native dialogs must run on the main thread"));
  }
  @autoreleasepool {
    NSSavePanel* panel = [NSSavePanel savePanel];
    if (!options.title.empty()) panel.title = to_nsstring(options.title);
    if (!options.default_path.empty()) {
      const std::string path = options.default_path;
      const auto slash = path.find_last_of("/\\");
      const std::string directory =
          slash == std::string::npos ? std::string() : path.substr(0, slash);
      const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
      if (!directory.empty()) {
        panel.directoryURL = [NSURL fileURLWithPath:to_nsstring(directory)];
      }
      if (!file.empty()) panel.nameFieldStringValue = to_nsstring(file);
    }
    NSArray<NSString*>* types = allowed_file_types(options);
    if (types.count > 0) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
      panel.allowedFileTypes = types;
#pragma clang diagnostic pop
    }
    if ([panel runModal] == NSModalResponseOK && panel.URL != nil) {
      return from_nsstring(panel.URL.path);
    }
    return std::string();
  }
}

Result<void> dialog_message(const std::string& title, const std::string& message,
                            const std::string& kind) {
  if (!main_thread()) {
    return unexpected(Error::runtime("native dialogs must run on the main thread"));
  }
  @autoreleasepool {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = title.empty() ? @"tauri-cpp" : to_nsstring(title);
    alert.informativeText = to_nsstring(message);
    if (kind == "warning") {
      alert.alertStyle = NSAlertStyleWarning;
    } else if (kind == "error") {
      alert.alertStyle = NSAlertStyleCritical;
    } else {
      alert.alertStyle = NSAlertStyleInformational;
    }
    [alert addButtonWithTitle:@"OK"];
    [alert runModal];
  }
  return {};
}

Result<std::string> clipboard_read_text() {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    NSString* text = [pasteboard stringForType:NSPasteboardTypeString];
    return text != nil ? from_nsstring(text) : std::string();
  }
}

Result<void> clipboard_write_text(const std::string& text) {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    [pasteboard setString:to_nsstring(text) forType:NSPasteboardTypeString];
  }
  return {};
}

bool clipboard_has_text() {
  @autoreleasepool {
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    return [pasteboard availableTypeFromArray:@[ NSPasteboardTypeString ]] != nil;
  }
}

Result<void> shell_open(const std::string& target) {
  @autoreleasepool {
    NSURL* url = nil;
    if (target.find("://") != std::string::npos) {
      url = [NSURL URLWithString:to_nsstring(target)];
    }
    if (url == nil) url = [NSURL fileURLWithPath:to_nsstring(target)];
    if (url == nil || ![[NSWorkspace sharedWorkspace] openURL:url]) {
      return unexpected(Error::io("failed to open `" + target + "`"));
    }
  }
  return {};
}
}  // namespace tauri::detail
// Application menu bar, tray icons and global shortcuts
// ---------------------------------------------------------------------------

@interface TauriMenuTarget : NSObject {
 @public
  tauri::detail::MenuClickCallback callback;
}
- (void)menuItemSelected:(id)sender;
@end

@implementation TauriMenuTarget
- (void)menuItemSelected:(id)sender {
  if (!callback) return;
  NSMenuItem* item = (NSMenuItem*)sender;
  NSString* identifier = [item.representedObject isKindOfClass:[NSString class]]
                             ? (NSString*)item.representedObject
                             : nil;
  if (identifier == nil) return;
  callback(tauri::detail::from_nsstring(identifier));
}
@end

namespace tauri::detail {

namespace {

struct MacMenuState {
  std::mutex mutex;
  __strong NSMenu* menu = nil;
  __strong TauriMenuTarget* target = nil;
  bool installed = false;
  bool visible = true;
};

MacMenuState& mac_menu_state() {
  static MacMenuState state;
  return state;
}

struct MacTrayState {
  __strong NSStatusItem* item = nil;
  __strong TauriMenuTarget* target = nil;
  __strong NSMenu* menu = nil;
  bool visible = true;
};

std::unordered_map<std::string, std::unique_ptr<MacTrayState>>& mac_trays() {
  static std::unordered_map<std::string, std::unique_ptr<MacTrayState>> trays;
  return trays;
}

std::mutex& mac_trays_mutex() {
  static std::mutex mutex;
  return mutex;
}

NSString* menu_key_equivalent(const Accelerator& accelerator) {
  const std::string& key = accelerator.key;
  if (key.size() == 1) {
    return [to_nsstring(key) lowercaseString];
  }
  if (key.size() >= 2 && key.front() == 'F') {
    const int number = std::atoi(key.c_str() + 1);
    if (number >= 1 && number <= 24) {
      const unichar character = static_cast<unichar>(NSF1FunctionKey + number - 1);
      return [NSString stringWithCharacters:&character length:1];
    }
  }
  static const std::unordered_map<std::string, unichar> kSpecial = {
      {"Enter", NSCarriageReturnCharacter},
      {"Escape", 0x1B},
      {"Space", ' '},
      {"Tab", 0x09},
      {"Backspace", 0x08},
      {"Delete", NSDeleteCharacter},
      {"Left", NSLeftArrowFunctionKey},
      {"Right", NSRightArrowFunctionKey},
      {"Up", NSUpArrowFunctionKey},
      {"Down", NSDownArrowFunctionKey},
      {"Home", NSHomeFunctionKey},
      {"End", NSEndFunctionKey},
      {"PageUp", NSPageUpFunctionKey},
      {"PageDown", NSPageDownFunctionKey},
      {"Comma", ','},
      {"Period", '.'},
      {"Slash", '/'},
      {"Semicolon", ';'},
      {"Quote", '\''},
      {"BracketLeft", '['},
      {"BracketRight", ']'},
      {"Minus", '-'},
      {"Equal", '='},
      {"Backquote", '`'},
      {"Backslash", '\\'},
  };
  auto it = kSpecial.find(key);
  if (it == kSpecial.end()) return @"";
  return [NSString stringWithCharacters:&it->second length:1];
}

NSEventModifierFlags menu_modifiers(const Accelerator& accelerator) {
  NSEventModifierFlags flags = 0;
  if (accelerator.shift) flags |= NSEventModifierFlagShift;
  if (accelerator.alt) flags |= NSEventModifierFlagOption;
  if (accelerator.control) flags |= NSEventModifierFlagControl;
  if (accelerator.meta || accelerator.command_or_control) {
    flags |= NSEventModifierFlagCommand;
  }
  return flags;
}

NSMenu* build_ns_menu(const std::vector<MenuItem>& items, TauriMenuTarget* target);

void append_ns_item(NSMenu* menu, const MenuItem& item, TauriMenuTarget* target) {
  if (item.kind == MenuItem::Kind::Separator) {
    [menu addItem:[NSMenuItem separatorItem]];
    return;
  }
  if (item.kind == MenuItem::Kind::Submenu) {
    NSMenuItem* parent = [[NSMenuItem alloc] initWithTitle:to_nsstring(item.text)
                                                    action:nil
                                             keyEquivalent:@""];
    parent.submenu = build_ns_menu(item.children, target);
    [menu addItem:parent];
    return;
  }
  NSMenuItem* entry = [[NSMenuItem alloc] initWithTitle:to_nsstring(item.text)
                                                 action:@selector(menuItemSelected:)
                                          keyEquivalent:menu_key_equivalent(item.accelerator)];
  entry.target = target;
  entry.representedObject = to_nsstring(item.id);
  entry.enabled = item.enabled ? YES : NO;
  entry.state = item.kind == MenuItem::Kind::Check && item.checked ? NSControlStateValueOn
                                                                   : NSControlStateValueOff;
  const NSEventModifierFlags modifiers = menu_modifiers(item.accelerator);
  if (modifiers != 0) entry.keyEquivalentModifierMask = modifiers;
  [menu addItem:entry];
}

NSMenu* build_ns_menu(const std::vector<MenuItem>& items, TauriMenuTarget* target) {
  NSMenu* menu = [[NSMenu alloc] initWithTitle:@""];
  menu.autoenablesItems = NO;
  for (const auto& item : items) append_ns_item(menu, item, target);
  return menu;
}

MacTrayState* find_tray_locked(const std::string& id) {
  auto it = mac_trays().find(id);
  return it == mac_trays().end() ? nullptr : it->second.get();
}

}  // namespace

Result<void> set_app_menu(const Menu& menu, MenuClickCallback callback) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("the menu must be installed on the main thread"));
  }
  @autoreleasepool {
    MacMenuState& state = mac_menu_state();
    std::lock_guard<std::mutex> lock(state.mutex);
    TauriMenuTarget* target = [[TauriMenuTarget alloc] init];
    target->callback = std::move(callback);
    NSMenu* main_menu = [[NSMenu alloc] initWithTitle:@""];
    main_menu.autoenablesItems = NO;
    for (const auto& item : menu.items()) {
      if (item.kind == MenuItem::Kind::Submenu) {
        NSMenuItem* parent = [[NSMenuItem alloc] initWithTitle:to_nsstring(item.text)
                                                        action:nil
                                                 keyEquivalent:@""];
        parent.submenu = build_ns_menu(item.children, target);
        [main_menu addItem:parent];
      } else {
        append_ns_item(main_menu, item, target);
      }
    }
    state.menu = main_menu;
    state.target = target;
    state.installed = YES;
    if (state.visible) {
      [NSApp setMainMenu:main_menu];
    }
  }
  return {};
}

Result<void> remove_app_menu() {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("the menu must be removed on the main thread"));
  }
  MacMenuState& state = mac_menu_state();
  std::lock_guard<std::mutex> lock(state.mutex);
  [NSApp setMainMenu:nil];
  state.menu = nil;
  state.target = nil;
  state.installed = false;
  return {};
}

Result<void> set_app_menu_visible(bool visible) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("the menu must be toggled on the main thread"));
  }
  MacMenuState& state = mac_menu_state();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.visible = visible;
  [NSApp setMainMenu:visible && state.installed ? state.menu : nil];
  return {};
}

Result<void> create_tray(const TrayCreateOptions& options, TrayMenuClickCallback menu_callback,
                         TrayClickCallback click_callback) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("tray icons must be created on the main thread"));
  }
  @autoreleasepool {
    std::lock_guard<std::mutex> lock(mac_trays_mutex());
    if (mac_trays().find(options.id) != mac_trays().end()) {
      return unexpected(
          Error::invalid_args("a tray icon with id `" + options.id + "` already exists"));
    }
    auto state = std::make_unique<MacTrayState>();
    NSStatusItem* item =
        [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    TauriMenuTarget* target = [[TauriMenuTarget alloc] init];
    target->callback = std::move(menu_callback);
    [item.button setTarget:target];
    [item.button setAction:@selector(menuItemSelected:)];
    state->item = item;
    state->target = target;
    state->menu = build_ns_menu(options.menu.items(), target);
    item.menu = state->menu;
    if (!options.tooltip.empty()) item.button.toolTip = to_nsstring(options.tooltip);
    if (!options.icon.empty()) {
      NSImage* image = [[NSImage alloc] initWithContentsOfFile:to_nsstring(options.icon)];
      if (image != nil) {
        image.size = NSMakeSize(18, 18);
        item.button.image = image;
      }
    }
    (void)click_callback;
    mac_trays().emplace(options.id, std::move(state));
  }
  return {};
}

Result<void> remove_tray(const std::string& id) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("tray icons must be removed on the main thread"));
  }
  std::lock_guard<std::mutex> lock(mac_trays_mutex());
  MacTrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  [[NSStatusBar systemStatusBar] removeStatusItem:state->item];
  mac_trays().erase(id);
  return {};
}

Result<void> set_tray_menu(const std::string& id, const Menu& menu,
                           TrayMenuClickCallback menu_callback) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("tray icons must be updated on the main thread"));
  }
  @autoreleasepool {
    std::lock_guard<std::mutex> lock(mac_trays_mutex());
    MacTrayState* state = find_tray_locked(id);
    if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
    TauriMenuTarget* target = [[TauriMenuTarget alloc] init];
    target->callback = std::move(menu_callback);
    state->target = target;
    state->menu = build_ns_menu(menu.items(), target);
    state->item.menu = state->menu;
  }
  return {};
}

Result<void> set_tray_tooltip(const std::string& id, const std::string& tooltip) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("tray icons must be updated on the main thread"));
  }
  std::lock_guard<std::mutex> lock(mac_trays_mutex());
  MacTrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  state->item.button.toolTip = to_nsstring(tooltip);
  return {};
}

Result<void> set_tray_visible(const std::string& id, bool visible) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("tray icons must be updated on the main thread"));
  }
  std::lock_guard<std::mutex> lock(mac_trays_mutex());
  MacTrayState* state = find_tray_locked(id);
  if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
  state->visible = visible;
  state->item.visible = visible;
  return {};
}

Result<void> set_tray_icon(const std::string& id, const std::string& icon) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("tray icons must be updated on the main thread"));
  }
  @autoreleasepool {
    std::lock_guard<std::mutex> lock(mac_trays_mutex());
    MacTrayState* state = find_tray_locked(id);
    if (state == nullptr) return unexpected(Error::not_found("unknown tray icon `" + id + "`"));
    NSImage* image = [[NSImage alloc] initWithContentsOfFile:to_nsstring(icon)];
    if (image != nil) {
      image.size = NSMakeSize(18, 18);
      state->item.button.image = image;
    }
  }
  return {};
}

bool tray_is_visible(const std::string& id) {
  std::lock_guard<std::mutex> lock(mac_trays_mutex());
  MacTrayState* state = find_tray_locked(id);
  return state != nullptr && state->visible;
}

// ---- Global shortcuts (Carbon hot keys) -----------------------------------

namespace {

struct MacHotkey {
  EventHotKeyRef reference = nullptr;
  std::uint32_t id = 0;
  std::function<void()> handler;
};

std::unordered_map<std::string, MacHotkey>& mac_hotkeys() {
  static std::unordered_map<std::string, MacHotkey> hotkeys;
  return hotkeys;
}

std::mutex& mac_hotkeys_mutex() {
  static std::mutex mutex;
  return mutex;
}

std::uint32_t next_hotkey_id() {
  static std::uint32_t id = 0;
  return ++id;
}

OSStatus hotkey_handler(EventHandlerCallRef, EventRef event, void*) {
  EventHotKeyID identifier{};
  GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(identifier),
                    nullptr, &identifier);
  std::function<void()> handler;
  {
    std::lock_guard<std::mutex> lock(mac_hotkeys_mutex());
    for (const auto& [accelerator, hotkey] : mac_hotkeys()) {
      (void)accelerator;
      if (hotkey.id == identifier.id) {
        handler = hotkey.handler;
        break;
      }
    }
  }
  if (handler) {
    try {
      handler();
    } catch (const std::exception& error) {
      logger()->error("global shortcut handler failed: {}", error.what());
    }
  }
  return noErr;
}

bool install_hotkey_handler() {
  static bool installed = false;
  if (installed) return true;
  EventTypeSpec event_type{};
  event_type.eventClass = kEventClassKeyboard;
  event_type.eventKind = kEventHotKeyPressed;
  const OSStatus status =
      InstallApplicationEventHandler(&hotkey_handler, 1, &event_type, nullptr, nullptr);
  installed = status == noErr;
  return installed;
}

Result<UInt32> mac_keycode_for(const std::string& key) {
  if (key.size() == 1) {
    static const char* kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    const char* position = std::strchr(kLetters, key.front());
    static const UInt32 kLetterCodes[26] = {0,  11, 8,  2,  14, 3, 5,  4,  34, 38, 40, 37, 46,
                                            45, 31, 35, 12, 15, 1, 17, 32, 9,  13, 7,  16, 6};
    if (position != nullptr) return kLetterCodes[position - kLetters];
    static const UInt32 kDigitCodes[10] = {29, 18, 19, 20, 21, 23, 22, 26, 28, 25};
    if (key.front() >= '0' && key.front() <= '9') return kDigitCodes[key.front() - '0'];
  }
  if (key.size() >= 2 && key.front() == 'F') {
    const int number = std::atoi(key.c_str() + 1);
    static const UInt32 kFunctionCodes[12] = {122, 120, 99,  118, 96,  97,
                                              98,  100, 101, 109, 103, 111};
    if (number >= 1 && number <= 12) return kFunctionCodes[number - 1];
  }
  static const std::unordered_map<std::string, UInt32> kNamed = {
      {"Enter", 36},       {"Escape", 53},       {"Space", 49},     {"Tab", 48},
      {"Backspace", 51},   {"Delete", 117},      {"Insert", 114},   {"Left", 123},
      {"Right", 124},      {"Up", 126},          {"Down", 125},     {"Home", 115},
      {"End", 119},        {"PageUp", 116},      {"PageDown", 121}, {"Comma", 43},
      {"Period", 47},      {"Slash", 44},        {"Semicolon", 41}, {"Quote", 39},
      {"BracketLeft", 33}, {"BracketRight", 30}, {"Minus", 27},     {"Equal", 24},
      {"Backquote", 50},   {"Backslash", 42},
  };
  auto it = kNamed.find(key);
  if (it == kNamed.end()) {
    return unexpected(Error::unsupported("unsupported accelerator key `" + key + "`"));
  }
  return it->second;
}

}  // namespace

Result<void> register_global_shortcut(const std::string& accelerator,
                                      std::function<void()> handler) {
  if (![NSThread isMainThread]) {
    return unexpected(Error::runtime("global shortcuts must be registered on the main thread"));
  }
  std::lock_guard<std::mutex> lock(mac_hotkeys_mutex());
  auto& hotkeys = mac_hotkeys();
  if (hotkeys.find(accelerator) != hotkeys.end()) {
    return unexpected(Error::invalid_args("shortcut `" + accelerator + "` is already registered"));
  }
  auto parsed = parse_accelerator(accelerator);
  if (!parsed) return unexpected(parsed.error());
  auto keycode = mac_keycode_for(parsed->key);
  if (!keycode) return unexpected(keycode.error());
  if (!install_hotkey_handler()) {
    return unexpected(Error::runtime("failed to install the Carbon hot key handler"));
  }

  UInt32 modifiers = 0;
  if (parsed->shift) modifiers |= shiftKey;
  if (parsed->alt) modifiers |= optionKey;
  if (parsed->control) modifiers |= controlKey;
  if (parsed->meta || parsed->command_or_control) modifiers |= cmdKey;

  MacHotkey hotkey;
  hotkey.id = next_hotkey_id();
  hotkey.handler = std::move(handler);
  EventHotKeyID identifier{};
  identifier.signature = 'TCpp';
  identifier.id = hotkey.id;
  const OSStatus status = RegisterEventHotKey(*keycode, modifiers, identifier,
                                              GetApplicationEventTarget(), 0, &hotkey.reference);
  if (status != noErr) {
    return unexpected(Error::runtime("failed to register global shortcut `" + accelerator + "`"));
  }
  hotkeys.emplace(accelerator, std::move(hotkey));
  return {};
}

Result<void> unregister_global_shortcut(const std::string& accelerator) {
  std::lock_guard<std::mutex> lock(mac_hotkeys_mutex());
  auto& hotkeys = mac_hotkeys();
  auto it = hotkeys.find(accelerator);
  if (it == hotkeys.end()) {
    return unexpected(Error::not_found("shortcut `" + accelerator + "` is not registered"));
  }
  UnregisterEventHotKey(it->second.reference);
  hotkeys.erase(it);
  return {};
}

void unregister_all_global_shortcuts() {
  std::lock_guard<std::mutex> lock(mac_hotkeys_mutex());
  auto& hotkeys = mac_hotkeys();
  for (const auto& [accelerator, hotkey] : hotkeys) {
    (void)accelerator;
    UnregisterEventHotKey(hotkey.reference);
  }
  hotkeys.clear();
}

// ---------------------------------------------------------------------------
// HTTP (NSURLSession) and update package launch
// ---------------------------------------------------------------------------

namespace {

std::string trim_header(std::string_view text) {
  const auto not_space = [](unsigned char character) { return !std::isspace(character); };
  auto begin = std::find_if(text.begin(), text.end(), not_space);
  auto end = std::find_if(text.rbegin(), text.rend(), not_space).base();
  if (begin >= end) return {};
  return std::string(begin, end);
}

Result<NSData*> perform_http_get(const std::string& url, const std::vector<std::string>& headers,
                                 long* status_out) {
  NSURL* nsurl = [NSURL URLWithString:to_nsstring(url)];
  if (nsurl == nil) {
    return unexpected(Error::io("invalid URL `" + url + "`"));
  }
  NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:nsurl];
  request.timeoutInterval = 60;
  request.HTTPMethod = @"GET";
  for (const auto& header : headers) {
    const std::size_t colon = header.find(':');
    if (colon == std::string::npos) continue;
    const std::string name = trim_header(std::string_view(header).substr(0, colon));
    const std::string value = trim_header(std::string_view(header).substr(colon + 1));
    if (name.empty()) continue;
    [request setValue:to_nsstring(value) forHTTPHeaderField:to_nsstring(name)];
  }

  __block NSData* response_data = nil;
  __block NSInteger status = 0;
  __block std::string error_message;
  dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
  NSURLSessionDataTask* task = [[NSURLSession sharedSession]
      dataTaskWithRequest:request
        completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
          if (error != nil) error_message = from_nsstring(error.localizedDescription);
          if (data != nil) response_data = data;
          if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
            status = ((NSHTTPURLResponse*)response).statusCode;
          }
          dispatch_semaphore_signal(semaphore);
        }];
  [task resume];
  if (dispatch_semaphore_wait(semaphore, dispatch_time(DISPATCH_TIME_NOW, 70 * NSEC_PER_SEC)) !=
      0) {
    return unexpected(Error::io("HTTP request timed out for `" + url + "`"));
  }
  if (!error_message.empty()) {
    return unexpected(Error::io(error_message));
  }
  if (status_out != nullptr) *status_out = static_cast<long>(status);
  return response_data;
}

}  // namespace

Result<HttpResponse> platform_http_get(const std::string& url,
                                       const std::vector<std::string>& headers) {
  @autoreleasepool {
    long status = 0;
    auto data = perform_http_get(url, headers, &status);
    if (!data) return unexpected(data.error());
    HttpResponse response;
    response.status = status;
    if (*data != nil) {
      response.body.assign(static_cast<const char*>((*data).bytes), (*data).length);
    }
    return response;
  }
}

Result<void> platform_http_download(const std::string& url,
                                    const std::filesystem::path& destination) {
  @autoreleasepool {
    long status = 0;
    auto data = perform_http_get(url, {}, &status);
    if (!data) return unexpected(data.error());
    if (status < 200 || status >= 300) {
      return unexpected(Error::io("HTTP " + std::to_string(status) + " for `" + url + "`"));
    }
    NSError* write_error = nil;
    if (![*data writeToFile:to_nsstring(destination.string())
                    options:NSDataWritingAtomic
                      error:&write_error]) {
      return unexpected(Error::io(write_error != nil
                                      ? from_nsstring(write_error.localizedDescription)
                                      : "cannot write the downloaded update"));
    }
    return {};
  }
}

Result<void> install_update_package(const std::filesystem::path& package) {
  @autoreleasepool {
    NSURL* url = [NSURL fileURLWithPath:to_nsstring(package.string())];
    if (url == nil || ![[NSWorkspace sharedWorkspace] openURL:url]) {
      return unexpected(Error::io("failed to launch the update package"));
    }
    return {};
  }
}
Result<void> set_window_menu(void* native_window, const Menu& menu, MenuClickCallback callback) {
  (void)native_window;
  (void)menu;
  (void)callback;
  return unexpected(Error::unsupported(
      "per-window menus are not supported on macOS; install an application-wide menu with "
      "Builder::menu/AppHandle::set_menu"));
}

Result<void> remove_window_menu(void* native_window) {
  (void)native_window;
  return unexpected(Error::unsupported("per-window menus are not supported on macOS"));
}
}  // namespace tauri::detail
