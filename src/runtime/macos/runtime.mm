// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// macOS backend: NSApplication run loop, NSWindow and WKWebView.

#include "runtime.hpp"

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <dispatch/dispatch.h>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <sys/wait.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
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
  if (self.core == nullptr) return;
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

}  // namespace tauri::detail
