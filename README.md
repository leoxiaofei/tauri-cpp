# tauri-cpp

English | [简体中文](README.zh-CN.md)

[![CI](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/ci.yml)
[![Lint](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/lint.yml/badge.svg)](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/lint.yml)
[![License: MIT OR Apache-2.0](https://img.shields.io/badge/license-MIT%20OR%20Apache--2.0-blue.svg)](LICENSE)

> [Tauri](https://github.com/tauri-apps/tauri)'s application framework, re-implemented in C++17:
> the same `Builder` / `AppHandle` / `WebviewWindow` / `Command` / `Event` mental model,
> with the backends swapped for **Windows (Win32 + WebView2)**, **macOS (AppKit + WKWebView)**
> and **Linux (GTK3 + WebKitGTK)**, and the project managed with CMake.

`tauri-cpp` is a **cross-platform desktop application framework**: you write business logic and
commands in C++, while the frontend stays HTML/CSS/JavaScript. It reproduces the core API shapes of
the Rust version of Tauri (`tauri::Builder`, `tauri::AppHandle`, `tauri::WebviewWindow`,
`TAURI_COMMAND`, `emit/listen`, `tauri.conf.json`) and keeps the same
"frontend → IPC → command → response" call chain as Tauri.

| Platform | Window | WebView | IPC transport |
| --- | --- | --- | --- |
| Windows 10/11 x64 | Win32 | Microsoft Edge WebView2 | `chrome.webview.postMessage` ↔ `PostWebMessageAsJson` |
| macOS 11+ (arm64/x86_64) | AppKit `NSWindow` | `WKWebView` | `webkit.messageHandlers.tauri` ↔ `evaluateJavaScript(receiveJson)` |
| Linux (X11/Wayland) | GTK3 `GtkWindow` | WebKitGTK 4.1 | `webkit.messageHandlers.tauri` ↔ `evaluateJavaScript(receiveJson)` |

- **Standard**: C++17 (the macOS backend is Objective-C++)
- **Build**: CMake ≥ 3.21; Windows: MSVC + Ninja; macOS: Xcode CLT + Ninja; Linux: GCC/Clang + GTK3/WebKitGTK
- **Dependencies**: 6 git submodules (yyjson / spdlog / asio / doctest / tl::expected / ed25519) + the platform WebView SDK
- **License**: MIT OR Apache-2.0

---

## Table of Contents

- [Features](#features)
- [Architecture](#architecture)
- [Directory Layout](#directory-layout)
- [Requirements](#requirements)
- [Build](#build)
- [Quick Start](#quick-start)
- [Using tauri-cpp From Another Project](#using-tauri-cpp-from-another-project)
- [Capabilities / ACL](#capabilities--acl)
- [JavaScript API](#javascript-api)
- [API Comparison with Rust Tauri](#api-comparison-with-rust-tauri)
- [Performance](#performance)
- [Testing](#testing)
- [Packaging](#packaging)
- [Third-Party Dependencies](#third-party-dependencies)
- [Known Limitations](#known-limitations)
- [Roadmap](#roadmap)
- [License](#license)

---

## Features

| Capability | Status | Notes |
| --- | --- | --- |
| Three-platform runtime | ✅ | Win32 + WebView2 / AppKit + WKWebView / GTK3 + WebKitGTK 4.1, core layer fully shared |
| `tauri::Builder` app construction | ✅ | `invoke_handler` / `setup` / `manage` / `plugin` / `on_window_event` / `on_page_load` / custom protocols |
| Command system | ✅ | `TAURI_COMMAND`, `TAURI_ASYNC_COMMAND`, `TAURI_COMMAND_NO_ARGS`; arguments deserialized from JSON by name |
| Argument injection | ✅ | `tauri::State<T>`, `tauri::AppHandle`, `tauri::WebviewWindow`, `tauri::Request` injected automatically |
| Managed state | ✅ | Type index + `shared_mutex`, safely reachable from async commands |
| Event system | ✅ | `emit` / `emit_to` / `listen` / `once` / `unlisten`, bidirectional between C++ and JS, with target filtering |
| Window management | ✅ | create/close, size/position, always-on-top, fullscreen, maximize/minimize, decorations, theme, DPI, center, drag |
| Multiple windows | ✅ | One independent WebView instance per window; Windows shares a single WebView2 environment |
| Asset protocol | ✅ | Windows `https://tauri.localhost/` (WebResourceRequested); macOS/Linux `tauri://localhost/` (WKURLSchemeHandler / WebKit URI scheme) |
| Custom protocols | ✅ | `Builder::register_uri_scheme_protocol`: Windows `https://<scheme>.localhost/`, macOS/Linux `<scheme>://localhost/` |
| Frontend initialization scripts | ✅ | Injects `core.js` / `api.js` / plugin scripts / per-window label metadata before the document is created |
| Async runtime | ✅ | asio `thread_pool`, `TAURI_ASYNC_COMMAND` + `async_runtime::spawn` |
| Path API | ✅ | Windows known folders; macOS `~/Library/*`; Linux XDG directories |
| Asset embedding tool | ✅ | `tauri_asset_embed` (CMake tool) embeds the frontend directory and config as C++ source |
| Built-in plugins | ✅ | `fs` / `dialog` / `clipboard` / `shell`, command names are `plugin:<name>\|<cmd>`, JS side has same-named APIs |
| Auto-updater | ✅ | `updater` plugin: manifest check, ed25519 (minisign) signature verification, download and launch the platform installer; HTTP via WinHTTP/NSURLSession/libcurl |
| Capabilities | ✅ | Tauri v2-style capabilities: per-window command allowlist + `allow`/`deny` scopes for fs paths; `capabilities/*.json` loaded automatically |
| Packaging | ✅ | CPack: Windows NSIS+ZIP, macOS DMG+tar.gz, Linux deb+tar.gz, CI produces packages automatically |
| Application menu bar | ✅ | Native menu bar on all three platforms; window-scoped menus supported (Windows/Linux, app-level only on macOS); `on_menu_event` + JS `menu` event |
| System tray | ✅ | Windows `Shell_NotifyIcon`, macOS `NSStatusItem`, Linux AppIndicator (falls back to `GtkStatusIcon` when unavailable), with menu and click events |
| Global shortcuts | ✅ | Windows `RegisterHotKey`, macOS Carbon Hot Key, Linux X11 `XGrabKey`; Wayland via xdg-desktop-portal GlobalShortcuts |


---

## Architecture

```
┌──────────────────────────── Your C++ App ─────────────────────────────┐
│  main()                                                               │
│   ├─ tauri::Context::from_config_file("tauri.conf.json")              │
│   ├─ tauri::Builder().invoke_handler(generate_handler<...>())         │
│   │        .manage(Counter{})                                         │
│   │        .setup(...).on_page_load(...)                              │
│   └─ builder.run(context) ────►  App::run()  ──► platform event loop  │
└───────────────────────────────────────────────────────────────────────┘
                                   │
        ┌──────────────────────────┼──────────────────────────┐
        ▼                          ▼                          ▼
  CommandRegistry             AppCore / StateManager      Listeners
  (name → fn pointers)        (window table, events, assets)  (C++ callbacks)
        │                          │                          │
        └───────────────► WebviewCore (one per window) ◄──────┘
                                   │
        ┌──────────────────────────┼───────────────────────────────┐
        ▼                          ▼                               ▼
  Windows: WindowImpl      macOS: WindowImpl              Linux: WindowImpl
  (HWND / DPI / theme)      (NSWindow / AppKit)            (GtkWindow)
        │                          │                               │
        ▼                          ▼                               ▼
  WebViewHost (WebView2)   WebViewHost (WKWebView)        WebViewHost (WebKitGTK)
```

**The full path of a single `invoke`**:

1. The frontend calls `await window.__TAURI__.invoke('greet', { name: 'Tauri' })`;
2. `core.js` allocates two callback ids (success/failure) and serializes `{cmd, callbackId, errorId, payload}`;
3. It is sent over the platform channel: WebView2 `postMessage`, WKWebView/WebKitGTK `webkit.messageHandlers.tauri.postMessage`;
4. `AppCore::handle_ipc_message()` parses it with yyjson and builds a `CommandContext`;
5. `CommandRegistry::invoke()` hits a `CommandEntry` (`unordered_map<string_view>`, lookup allocates nothing);
6. The command wrapper decodes JSON by argument name and injects `State<T>` / `AppHandle` / `WebviewWindow`;
7. The return value is serialized directly by `JsonWriter` into `{"type":"response","id":..,"ok":true,"data":...}`;
8. Windows uses `PostWebMessageAsJson`; macOS/Linux evaluate
   `window.__TAURI_INTERNALS__.receiveJson("<json>")`, and `core.js` calls `runCallback` to settle the Promise.

All main-thread work is queued into the `EventLoop`'s deferred queue (Windows: `PostMessage` + `WM_APP`;
macOS: `dispatch_async(main_queue)`; Linux: `g_idle_add`),
and script execution or message delivery is **never re-entered inside a WebView event callback** — a constraint
shared by all three WebView engines.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for a more detailed design write-up.

---

## Directory Layout

```
tauri-cpp/
├─ CMakeLists.txt                 top-level project (selects the backend per platform)
├─ cmake/
│  ├─ TauriDependencies.cmake     submodule dependencies (yyjson/spdlog/asio/doctest/expected)
│  ├─ WebView2.cmake              WebView2 SDK (NuGet download + cache, Windows only)
│  ├─ EmbedScripts.cmake          generates js/*.js as C++ raw string literals
│  └─ EmbedAssets.cmake           embeds the frontend directory as a C++ asset table
├─ include/tauri/                 public headers (application developers only need this layer)
│  ├─ tauri.hpp                   umbrella header
│  ├─ app.hpp / command.hpp / event.hpp / ipc.hpp / json.hpp
│  ├─ window.hpp / webview.hpp / webview_window.hpp
│  ├─ config.hpp / state.hpp / plugin.hpp / assets.hpp / path.hpp / async.hpp / dpi.hpp
│  └─ detail/                     preprocessor and argument decoding details
├─ src/
│  ├─ core/                       platform-independent core (JSON, commands, events, IPC, config, assets)
│  │  ├─ path_win32.cpp           Windows known folders
│  │  └─ path_posix.cpp           macOS/Linux XDG & Library directories
│  └─ runtime/
│     ├─ runtime_common.hpp       window/WebView options and platform utility declarations shared by the three platforms
│     ├─ win32/                   Win32 event loop, window, WebView2 host
│     ├─ macos/                   NSApplication/NSWindow + WKWebView (Objective-C++)
│     └─ linux/                   GTK3 + WebKitGTK
├─ js/                            core.js (IPC bridge, auto-detects the three transports) + api.js
├─ tools/asset_embed.cpp          frontend asset embedding tool
├─ examples/hello/                runnable example app (with an end-to-end --self-test)
├─ tests/                         doctest unit tests
├─ bench/                         C++ benchmarks + Rust serde_json baseline (Windows)
├─ scripts/                       build scripts (build.ps1 / build.sh), dependency bootstrap, reference source fetching
└─ .github/workflows/             CI (three platforms) / benchmark / code formatting workflows
```

---

## Requirements

| Component | Version | Notes |
| --- | --- | --- |
| **Windows** | 10 1809+ / 11 x64 | MSVC 2022+ (v143), WebView2 Runtime (bundled with Win11) |
| **macOS** | 11+ | Xcode Command Line Tools (clang + SDK), WKWebView ships with the system |
| **Linux** | any reasonably recent distro | GCC 11+/Clang 14+, `libgtk-3-dev`, `libwebkit2gtk-4.1-dev`, `libcurl4-openssl-dev`, `libx11-dev`, `libayatana-appindicator3-dev` (optional), `pkg-config`, `dpkg-deb` (packaging) |
| CMake | ≥ 3.21 | |
| Ninja | ≥ 1.10 | Optional, preferred by the scripts; Make/VS generators also work |
| Git | any | Needed to initialize the submodules |
| WebView2 SDK | 1.0.3351.48 | Windows only, CMake downloads it from NuGet automatically; use `-DTAURI_WEBVIEW2_SDK_DIR=` to point at an offline directory |
| Rust (benchmark baseline only) | 1.66+ | Required by `bench/rust_baseline`; skip it if you do not build the benchmarks |

Installing the Linux dependencies (Debian/Ubuntu):

```bash
sudo apt-get install -y build-essential cmake ninja-build pkg-config \
     libgtk-3-dev libwebkit2gtk-4.1-dev libcurl4-openssl-dev libx11-dev libayatana-appindicator3-dev
# On a machine without a desktop, running the GUI tests also needs: xvfb
```

---

## Build

### Windows

```powershell
git submodule update --init --recursive
pwsh -File scripts/build.ps1 -BuildType Release -RunTests
.\build\examples\hello\HelloTauri.exe
```

### macOS / Linux

```bash
git submodule update --init --recursive
./scripts/build.sh Release          # build + ctest
./scripts/build.sh Debug --gui      # additionally run the real-WebView end-to-end self-test
                                    # Linux wraps it in xvfb-run automatically
```

Manual build (any platform):

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DTAURI_BUILD_TESTS=ON -DTAURI_BUILD_EXAMPLES=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Optional switches:

| Option | Default | Effect |
| --- | --- | --- |
| `TAURI_BUILD_TESTS` | ON | Builds `tauri_tests` |
| `TAURI_BUILD_EXAMPLES` | ON | Builds `HelloTauri` |
| `TAURI_BUILD_BENCHMARKS` | OFF | Builds `tauri_bench` (currently Windows only) |
| `TAURI_ENABLE_GUI_TESTS` | OFF | Registers `HelloTauri --self-test` with CTest (needs a display environment) |
| `TAURI_WARNINGS_AS_ERRORS` | OFF | MSVC `/WX` / GCC `-Werror` |
| `TAURI_WEBVIEW2_SDK_DIR` | empty | Offline SDK directory on Windows (contains `build/native/include`) |

> The first Windows configure downloads the ~8.5 MB WebView2 SDK from nuget.org, and later runs use the
> `build/_deps/webview2` cache. In CI that directory is cached by `actions/cache`.

---

## Quick Start

A minimal runnable app (see [examples/hello/src/main.cpp](examples/hello/src/main.cpp) for the full version):

```cpp
#include <tauri/tauri.hpp>

struct Counter { int value = 0; };

// Sync command: arguments are deserialized from the JS payload by name
TAURI_COMMAND(greet, (std::string, name)) {
  return std::string("Hello, ") + name + "! (from C++17)";
}

// Async command: runs on the asio thread pool, the response returns to the main thread
TAURI_ASYNC_COMMAND(add_numbers, (int, a), (int, b)) { return a + b; }

// Inject managed state
TAURI_COMMAND(bump_counter, (tauri::State<Counter>, counter)) {
  return ++counter->value;
}

int main() {
  auto context = tauri::Context::from_config_file("tauri.conf.json");
  if (!context) return 1;

  tauri::Builder builder;
  builder.invoke_handler(tauri::generate_handler<greet, add_numbers, bump_counter>())
         .manage(Counter{})
         .setup([](tauri::AppHandle& app) {
           app.emit("app-ready", std::string("ready"));
         })
         .run(*context);   // blocks until exit
  return 0;
}
```

The matching `tauri.conf.json` (same fields as Tauri v2):

```json
{
  "productName": "HelloTauri",
  "version": "0.1.0",
  "identifier": "com.example.hello",
  "build": { "frontendDist": "frontend" },
  "app": {
    "windows": [
      { "label": "main", "title": "Hello", "width": 980, "height": 700, "center": true }
    ]
  }
}
```

The frontend (any script inside `frontend/index.html`):

```html
<script type="module">
  const reply = await window.__TAURI__.invoke('greet', { name: 'Tauri' });
  document.body.textContent = reply;

  const unlisten = await window.__TAURI__.listen('backend-ping', (event) => {
    console.log('event payload:', event.payload);
  });

  await window.__TAURI__.window.getCurrent().setTitle('Renamed');
</script>
```

`Context::from_config_file` loads the frontend directory according to `build.frontendDist` (relative to
the config file); you can also use `Context::from_json(json).set_assets_directory(dir)` or
`AssetResolver::from_table(&embedded_assets)` to use in-memory assets (the example embeds them by default,
so the artifact is a single distributable file).

---

## Using tauri-cpp From Another Project

Add the repository as a git submodule and pull it in with `add_subdirectory()`:

```cmake
set(TAURI_BUILD_TESTS OFF)          # examples, tests and packaging are off by default when
add_subdirectory(third_party/tauri-cpp)   # tauri-cpp is not the top-level project

add_executable(my_app src/main.cpp)
target_link_libraries(my_app PRIVATE tauri)
```

- **Shared dependencies are reused.** If the host already defines `spdlog::spdlog`, `asio::asio` (or `asio`) or
  `doctest::doctest`, tauri-cpp links against them instead of building its own copy, and the matching submodule
  under `tauri-cpp/third_party/` is not required. The host keeps control of the include path and compile
  definitions, so the whole program sees one version of each header.
- **No automatic `main` window without a frontend.** When `app.windows` is empty and there are neither embedded
  assets nor a `frontendDist` / `devUrl`, the application starts without any window; build the windows you need in
  `setup` with `WebviewWindowBuilder` (for example around a local HTTP server). With a frontend, the fallback
  `main` window is still created.
- **The host's logger is kept.** When the application installs its own default spdlog logger before building the
  app, `tauri::init_logger()` no longer replaces it: tauri-cpp logs through the host logger and leaves its level
  alone. Without a host logger the `tauri` logger writing to stdout is created as before.
- **Platform services for C++ code** live in `<tauri/system.hpp>`: `tauri::system::open()` (system browser),
  `tauri::system::save_dialog()` and `tauri::system::message_box()`. They call the same implementations as the
  `shell` and `dialog` plugins and are meant for code outside IPC, for example inside an `on_navigation` handler:

```cpp
auto window = tauri::WebviewWindowBuilder::create(app.core(), "main", tauri::WebviewUrl::external(url))
    .on_navigation([](const std::string& target) {
      if (target.rfind("https://", 0) == 0 && !is_mine(target)) {
        tauri::system::open(target);   // hand external links to the system browser
        return false;
      }
      return true;
    })
    .build();
```

- **Embedding a frontend**: `include(EmbedAssets)` then `tauri_embed_assets(<target> INPUT <dir> OUTPUT <file.cpp>)`.
  The tool is found next to the CMake module, the generated unit is rebuilt when any file under `INPUT` changes,
  and the bytes are emitted as hex string literals (an initializer list takes the compiler minutes on a few
  megabytes; string literals take seconds).

---

## Capabilities / ACL

Tauri v2-style capabilities: grant commands per window, and optionally restrict which directories `fs` may access with path globs.

```json
{
  "app": {
    "security": {
      "capabilities": [
        {
          "identifier": "main-window",
          "description": "main window",
          "windows": ["main"],
          "permissions": [
            "core:app:default",
            "core:event:default",
            "core:window:allow-set-title",
            "clipboard:default",
            {
              "identifier": "fs:allow-read-text-file",
              "allow": [{ "path": "$TEMP" }, { "path": "$TEMP/**" }],
              "deny": [{ "path": "$TEMP/secret/**" }]
            }
          ]
        }
      ]
    }
  }
}
```

Capabilities can also live in `capabilities/*.json`: when no identifiers are listed explicitly in
`app.security.capabilities`, all of them are enabled automatically; when they are listed explicitly, only the
listed ones are enabled (inline objects and identifiers can still be mixed).

Semantics:

- **No capability configured** → the ACL is disabled and every command is available (backwards compatible).
- **Once configured**: plugin/core commands must be explicitly granted by a capability whose `windows` matches;
  app-defined commands are allowed by default (consistent with Tauri v2).
- Permission identifiers: `<plugin>:default`, `<plugin>:allow-<command>`,
  `core:<module>:default`, `core:<module>:allow-<command>`, `*`.
  Permission names use kebab-case (`allow-read-text-file`) and are normalized against the snake_case
  command names internally.
- `windows` is an array of window labels, `"*"` means all windows.
- **fs scope**: a permission object may carry `allow` / `deny` path arrays; path variables support
  `$APPDATA`, `$APPCONFIG`, `$APPLOCALDATA`, `$APPCACHE`, `$APPLOG`, `$TEMP`,
  `$HOME`, `$DESKTOP`, `$DOCUMENT`, `$RESOURCE`, `$EXE`, `$CURRENT`.
  `*` does not cross directories, `**` does; `deny` takes precedence.
- When denied, the frontend receives an explicit error:
  - `command \`...\` is not allowed by the application capabilities`
  - `path \`...\` is outside the allowed fs scope`

Limitations (the gap to Tauri's full ACL): no remote URL / platform filtering, no IPC
isolation, and no gating of app commands; the fs scope is lexical path matching (avoid symlinks yourself).

## JavaScript API

The framework injects two scripts before the document is created (sources: [js/core.js](js/core.js), [js/api.js](js/api.js)):

| Global object | Contents |
| --- | --- |
| `window.__TAURI_INTERNALS__` | `invoke`, `transformCallback`, `unregisterCallback`, `runCallback`, `receive`, `receiveJson`, `metadata.currentWindow.label` |
| `window.__TAURI__` | `invoke`, `listen`, `once`, `emit`, `emitTo`, `app`, `path`, `window`, `webview` |

`core.js` auto-detects the host channel: `window.chrome.webview` (WebView2) or
`window.webkit.messageHandlers.tauri` (WKWebView / WebKitGTK).

### Window API

```js
const win = window.__TAURI__.window.getCurrent();
await win.setTitle('x');      await win.title();
await win.setSize({ width: 1100, height: 760 });
await win.innerSize();        await win.outerPosition();
await win.setResizable(false); await win.isResizable();
await win.setAlwaysOnTop(true);
await win.setFullscreen(true); await win.isFullscreen();
await win.maximize();          await win.unmaximize(); await win.isMaximized();
await win.minimize();          await win.unminimize(); await win.isMinimized();
await win.show();              await win.hide();      await win.isVisible();
await win.setFocus();          await win.center();    await win.scaleFactor();
await win.setTheme('dark');    await win.theme();     await win.startDragging();
await win.emit('event', {});   await win.listen('event', cb);
```

### Plugin API

```js
const { fs, dialog, clipboard, shell } = window.__TAURI__;

// fs: paths may be absolute, or use baseDir to pick a Tauri base directory
await fs.writeTextFile('notes.txt', 'hello', { baseDir: 'AppData' });
const text = await fs.readTextFile('notes.txt', { baseDir: 'AppData' });
const entries = await fs.readDir('', { baseDir: 'AppData' }); // [{name,path,isFile,isDirectory,size}]
await fs.mkdir('cache/sub', { baseDir: 'AppCache', recursive: true });
await fs.rename('a.txt', 'b.txt', { baseDir: 'Temp' });
await fs.copy('a.txt', 'c.txt', { baseDir: 'Temp' });
const meta = await fs.metadata('notes.txt', { baseDir: 'AppData' });
await fs.remove('notes.txt', { baseDir: 'AppData' });

// dialog: native file/message dialogs (filters syntax "Images:png,jpg;Text:txt,md")
const files = await dialog.open({ title: 'Pick images', filters: 'Images:png,jpg', multiple: true });
const target = await dialog.save({ defaultPath: 'export.txt' });
await dialog.message('Done', 'Export finished', 'info');

// clipboard / shell
await clipboard.writeText('copied');
const copied = await clipboard.readText();
await shell.open('https://example.com');

// menu: clicking a menu item fires both the C++ callback and the JS "menu" event
window.__TAURI__.listen('menu', (event) => console.log(event.payload)); // {id, source, window?}
await window.__TAURI__.menu.click('custom-action'); // handy for automation/custom triggers

// window-scoped menu (Windows/Linux; throws unsupported on macOS)
const win = window.__TAURI__.window.getCurrent();
await win.setMenu([{ id: 'win-action', text: 'Window Action' }]);
await win.removeMenu();
```

The corresponding C++ side:

```cpp
tauri::TrayIconOptions tray;
tray.id = "main";
tray.tooltip = "HelloTauri";
tray.menu = tauri::Menu::default_app_menu();

tauri::Builder builder;
builder.menu(tauri::Menu::with_items({
           tauri::MenuItem::submenu("App", {
               tauri::MenuItem::normal("about", "About"),
               tauri::MenuItem::separator_item(),
               tauri::MenuItem::normal("quit", "Quit", "CmdOrCtrl+Q")})}))
       .on_menu_event([](tauri::AppHandle& app, const std::string& id) {
         if (id == "about") app.emit("about-requested", std::string("v0.1.0"));
       })
       .tray(std::move(tray))
       .on_tray_icon_event([](tauri::AppHandle&, const tauri::TrayIconEvent& event) { /* ... */ })
       .global_shortcut("CmdOrCtrl+Shift+T", [] { /* ... */ });
```

At runtime you can also call `app.set_menu(...)`, `app.show_menu()`, `app.hide_menu()`,
`app.tray_by_id("main").set_tooltip("...")`, `app.register_global_shortcut(...)`.

### Updater

The `plugins.updater` config (same shape as Tauri's updater config):

```json
{
  "plugins": {
    "updater": {
      "endpoints": ["https://example.com/{{target}}/{{arch}}/{{current_version}}"],
      "pubkey": "RWQ4wGHx5NCQMNhodwDqz4U3qjz9UtCWPf2RZP5EUtK3I+vkJm+VOEpA"
    }
  }
}
```

The server returns `latest.json` (Tauri format):

```json
{
  "version": "0.2.0",
  "notes": "fixes",
  "pub_date": "2026-01-01T00:00:00Z",
  "platforms": {
    "windows-x86_64": {
      "signature": "untrusted comment: ...\nRUQ...\n...",
      "url": "https://example.com/HelloTauri_0.2.0_x64-setup.exe"
    },
    "darwin-aarch64": { "signature": "...", "url": "..." },
    "linux-x86_64": { "signature": "...", "url": "..." }
  }
}
```

Usage:

```js
const update = await window.__TAURI__.updater.check();
if (update) {
  console.log('new version', update.version, update.notes);
  const installed = await window.__TAURI__.updater.downloadAndInstall();
  console.log('launched installer for', installed);
}
```

```cpp
tauri::Builder builder;
builder.plugin(std::make_shared<tauri::plugins::UpdaterPlugin>());
// or use the core API directly:
tauri::Updater updater(tauri::updater_config_from_app(app));
if (auto update = updater.check(); update && update->has_value()) {
  auto package = updater.download_and_verify(**update);   // verify the minisign signature
  if (package) tauri::detail::install_update_package(*package);
}
```

Signatures are produced with the standard `minisign` tool:

```bash
minisign -G -p pub.key -s sec.key          # generate keys (put pubkey into the config)
minisign -S -s sec.key -m HelloTauri_0.2.0_x64-setup.exe
# put the contents of the .minisig file into the platform entry's signature field
```

The updater supports both `Ed` (BLAKE2b prehashed) and `ED` (legacy) minisign signatures, and verifies
the trusted comment's global signature; a `file://` endpoint can be used for offline/testing scenarios.

### IPC Wire Protocol (interoperable with other frontends/hosts)

| Direction | Message |
| --- | --- |
| JS → C++ | `{"cmd":"greet","callbackId":1,"errorId":2,"payload":{...}}` (string) |
| C++ → JS success | `{"type":"response","id":1,"ok":true,"data":<return value JSON>}` |
| C++ → JS failure | `{"type":"response","id":2,"ok":false,"data":<error JSON>}` |
| C++ → JS event | `{"type":"event","event":"...","payload":<JSON>,"ids":[listener ids]}` |

Windows delivers via `PostWebMessageAsJson`; macOS/Linux deliver by evaluating
`window.__TAURI_INTERNALS__.receiveJson(<string literal>)` (isomorphic to Tauri's
`eval` fallback path).

The built-in commands are named after Tauri v2: `plugin:event|listen`, `plugin:window|set_title`,
`plugin:webview|eval`, `plugin:app|version`, `plugin:path|resolve`, and so on.

---

## API Comparison with Rust Tauri

| Rust (`tauri`) | C++ (`tauri`) | Notes |
| --- | --- | --- |
| `tauri::Builder::default()` | `tauri::Builder()` | |
| `.invoke_handler(tauri::generate_handler![greet])` | `.invoke_handler(tauri::generate_handler<greet>())` | the macro generates the command struct |
| `#[tauri::command] fn greet(name: String) -> String` | `TAURI_COMMAND(greet, (std::string, name)) { ... }` | the parameter name is the JSON field |
| `async fn` + `.await` | `TAURI_ASYNC_COMMAND(...)` | runs on the asio thread pool |
| `tauri::State<'_, T>` | `tauri::State<T>` | a value handle, a pointer internally |
| `tauri::AppHandle` | `tauri::AppHandle` | copyable handle |
| `tauri::WebviewWindow` | `tauri::WebviewWindow` | |
| `app.emit("x", payload)` | `app.emit("x", payload)` | templates serialize automatically |
| `app.listen("x", handler)` | `app.listen("x", handler)` | returns an `EventId` |
| `EventTarget::any()/app()/window(label)` | `EventTarget::any()/app()/window(label)` | equivalent |
| `tauri::Manager::manage` / `state` | `Builder::manage` / `AppHandle::state<T>()` | |
| `tauri::plugin::Plugin` | `tauri::Plugin` (`name/initialize/commands/initialization_script`) | |
| `tauri.conf.json` | the same `tauri.conf.json` | field names are kept identical |
| `WebviewUrl::App(PathBuf)` | `WebviewUrl::app("index.html")` | |
| `tauri::ipc::InvokeError` | `tauri::InvokeError` + throwing exceptions | exceptions are caught by the command wrapper and serialized |
| `Result<T, tauri::Error>` | `tauri::Result<T>` (`tl::expected`) | commands may also `throw tauri::Error` directly |
| `serde_json::Value` | `tauri::Json` / `tauri::JsonRef` | zero-copy read-only views |
| `#[derive(Serialize, Deserialize)]` | `TAURI_JSON_CODEC(Type, (json_key, member), ...)` | field name mapping |
| `WebviewUrl::App` origin | Win: `https://tauri.localhost/`; mac/Linux: `tauri://localhost/` | matches Tauri's platform conventions |

---

## Performance

"Performance no worse than the Rust implementation" is a hard requirement, so the repository ships two
**isomorphic benchmarks**: `bench/rust_baseline` (serde_json) and `bench/bench_ipc.cpp` (tauri-cpp + yyjson +
command registry). Both sides use the same payload, the same iteration counts and the same warmup (50,000 iterations).

**Environment**: Intel Core Ultra 7 265K / Windows 11 Pro 28000 / MSVC 19.51 Release (`/O2`) /
rustc 1.100.0 Release / serde_json 1.0.157. C++ takes the best of 5 runs, Rust is a single run in the same round.

| Benchmark | Iterations | Rust (serde_json) | C++ (yyjson) | Speedup |
| --- | ---: | ---: | ---: | ---: |
| `json_decode`: parse the payload + read 4 fields | 1,000,000 | 841.9 ns/op | **177.5 ns/op** | **4.74×** |
| `json_encode`: build and serialize a response object | 1,000,000 | 342.2 ns/op | **255.4 ns/op** | **1.34×** |
| `command_dispatch`: parse the IPC message + decode arguments + call the command + serialize the response | 500,000 | 1248.4 ns/op | **519.0 ns/op** | **2.41×** |

Absolute C++ performance on macOS / Linux (same benchmarks, best of 3 runs):

| Platform | Machine / compiler | `json_decode` | `json_encode` | `command_dispatch` |
| --- | --- | ---: | ---: | ---: |
| macOS | Apple M6 / Clang 21.0.0, macOS 27.2.1 | 98.9 ns | 130.1 ns | 252.2 ns |
| Linux | Xeon D-1581 @ 1.80 GHz / GCC 13.3.0, Linux Mint 22.3 | 363.8 ns | 639.1 ns | 1078.9 ns |

> The Linux test machine has a low clock speed, so those numbers only show that the backend adds no extra
> overhead; the Rust baseline needs cargo, so the same-machine comparison has so far only been done on Windows.

Reproduce (all three platforms):

```bash
cmake -S . -B build-rel -G Ninja -DCMAKE_BUILD_TYPE=Release -DTAURI_BUILD_BENCHMARKS=ON
cmake --build build-rel --target tauri_bench
./build-rel/bench/tauri_bench --out=bench-results/tauri_bench.json
```

```powershell
# Windows
pwsh -File scripts/build.ps1 -BuildType Release -BuildDir build-rel `
     -ExtraArgs -DTAURI_BUILD_BENCHMARKS=ON
.\build-rel\bench\tauri_bench.exe --out=bench-results/tauri_bench.json

# Rust baseline (needs cargo)
cd bench\rust_baseline
cargo run --release --locked
```

CI's Release job runs the C++ benchmarks on all three platforms and uploads a `bench-results-<os>` artifact.

The core layer (JSON/IPC/events/commands) is shared by all three platforms, and the macOS/Linux backends
introduce no extra IPC parsing overhead.

Design tradeoffs made for performance:

- **yyjson + zero-copy views**: the JSON text is parsed once, `JsonRef` only stores offsets into the document
  with no DOM copy; yyjson unescapes in place, so strings are plain `string_view`.
- **No intermediate serde `Value`**: command arguments are decoded straight from the parse tree into the target
  type by name.
- **The command table is `unordered_map<string_view, fn>`**: command names are compile-time literals, so lookups
  allocate nothing.
- **Responses are written directly with `JsonWriter`**: no two-pass "build a DOM, then serialize" overhead;
  `RawJson` can be passed through verbatim.
- **Batched event delivery**: a single `emit` aggregates listener ids per window and sends only one message.

> Note: both benchmark sets are single-machine, single-run numbers; the Rust side uses the ordinary
> `serde_json::Value` usage (no hand-written `Deserialize`), while the C++ side goes through the framework's
> real registry dispatch path. The numbers illustrate the order of magnitude and are not a cross-machine
> promise. The benchmark sources and the raw JSON results live in
> `bench/` and `bench/rust_baseline/results.json`.

---

## Packaging

The repository ships CPack configuration ([cmake/TauriPackaging.cmake](cmake/TauriPackaging.cmake)), enabled
by default together with the example (`-DTAURI_ENABLE_PACKAGING=ON`, can be turned off):

```powershell
# Windows
pwsh scripts/package.ps1 -BuildDir build -BuildType Release

# macOS / Linux
./scripts/package.sh build Release

# or go through CMake directly
cmake --build build --target package
```

Artifacts land in `build/packages/`:

| Platform | Artifact | Notes |
| --- | --- | --- |
| Windows | `HelloTauri-<version>-win64.exe` (NSIS) + `.zip` | falls back to `.zip` when NSIS is not installed; the NSIS installer supports silent `/S` |
| macOS | `HelloTauri-<version>-Darwin.dmg` (containing `HelloTauri.app`) + `.tar.gz` | the app bundle carries `Info.plist` and `HelloTauri.icns` |
| Linux | `hellotauri_<version>_amd64.deb` + `.tar.gz` | installs into `/usr/bin`, ships a `.desktop` file and hicolor icons |

CI's Release job packages automatically and uploads three artifacts: `hello-tauri-windows-package`,
`hello-tauri-macos-package`, `hello-tauri-linux-package`.

The packaging rules use HelloTauri as the example: for your own app target, just follow the `install()` rules in
[examples/hello/CMakeLists.txt](examples/hello/CMakeLists.txt).
The Linux package's runtime dependencies are declared in `CPACK_DEBIAN_PACKAGE_DEPENDS` (GTK3, WebKitGTK 4.1, libcurl, X11, AppIndicator).
There is currently no code signing/notarization (macOS Gatekeeper and Windows SmartScreen will warn), and no AppImage.

## Testing

```bash
# Unit tests (62 test cases; 364 assertions on Windows)
ctest --test-dir build --output-on-failure
# or run them directly
./build/tests/tauri_tests
```

Real-WebView end-to-end tests (create a window, load the embedded page, then run 14 steps of command/event/window/plugin/menu/window-menu/updater/capabilities calls and exit):

```bash
# Linux (no desktop environment)
xvfb-run -a ./build/examples/hello/HelloTauri --self-test
# macOS / Windows
./build/examples/hello/HelloTauri --self-test
```

The GUI test can also be registered with CTest: `-DTAURI_ENABLE_GUI_TESTS=ON` (wrapped in `xvfb-run` automatically on Linux).

| Test | Coverage | Windows | macOS | Linux |
| --- | --- | --- | --- | --- |
| `test_json` | parsing/serialization, escaping, arrays/objects, `Codec`, `TAURI_JSON_CODEC`, error paths | ✅ | ✅ | ✅ |
| `test_core` | config parsing, state, event targets/`once`, command dispatch (sync/async/injection/errors) | ✅ | ✅ | ✅ |
| `test_assets` | MIME, percent-decoding, in-memory asset tables, directory assets, path traversal protection | ✅ | ✅ | ✅ |
| `test_path` | App directories, system directories, relative path resolution, invalid directories | ✅ | ✅ | ✅ |
| `hello --self-test` | window creation, asset protocol, IPC, commands, state, events, the full window API path | ✅ | ✅ | ✅ (xvfb) |

Actual output (identical on all three platforms):

```
[self-test] greet -> Hello, Tauri! (from C++17)
[self-test] add_numbers -> 42
[self-test] state counter -> 0 then 1
[self-test] window -> {"label":"main","title":"Hello, Tauri C++","scaleFactor":1,"visible":true}
[self-test] app -> HelloTauri 0.1.0
[self-test] async command -> 81
[self-test] event round trip -> {"from":"webview"}
[self-test] window title -> Hello, Tauri C++ (self-test)
```

---

## Third-Party Dependencies

Every library linked into the artifacts is pinned to a release tag through **git submodule** (`.gitmodules`):

| Library | Version | License | Purpose |
| --- | --- | --- | --- |
| [yyjson](https://github.com/ibireme/yyjson) | 0.13.0 | MIT | JSON parsing/serialization (the performance core) |
| [spdlog](https://github.com/gabime/spdlog) | 1.17.0 | MIT | logging |
| [asio](https://github.com/chriskohlhoff/asio) | 1.39.0 | BSL-1.0 | async thread pool, main-thread dispatch |
| [doctest](https://github.com/doctest/doctest) | 2.5.3 | MIT | unit tests |
| [tl::expected](https://github.com/TartanLlama/expected) | 1.3.1 | CC0-1.0 | `tauri::Result<T>` (C++17 has no `std::expected`) |
| [ed25519](https://github.com/orlp/ed25519) | master (`b1f19fa`) | zlib | minisign signature verification for update packages |

Platform SDKs (not linkable third-party libraries, so they cannot be expressed as git submodules):

| Platform | Dependency | How it is obtained |
| --- | --- | --- |
| Windows | Microsoft.Web.WebView2 1.0.3351.48 | CMake downloads it from NuGet and caches it (`cmake/WebView2.cmake`) |
| macOS | Cocoa / WebKit / QuartzCore | Xcode SDK system frameworks |
| Linux | GTK3 + WebKitGTK 4.1 + libcurl | distro packages (`libgtk-3-dev`, `libwebkit2gtk-4.1-dev`, `libcurl4-openssl-dev`), located by CMake via PkgConfig/find_package |
| Windows/macOS | WinHTTP / NSURLSession | part of the OS, no extra dependency |

Selection principle: mature, cross-platform, zero/low runtime cost; JSON and logging are on the hot path, so the fastest current C implementations were chosen directly.

---

## Known Limitations

- **Capabilities are a subset of Tauri's ACL**: only command-level + fs path-level control, with no remote URL /
  platform filtering, no IPC isolation and no per-argument schema; app-defined commands are allowed by default;
  the fs scope is lexical path matching, so symlinks must be avoided by the app itself.
- **`TAURI_COMMAND` syntax is the C++ variant**: `TAURI_COMMAND(name, (type, arg), ...) { ... }`,
  not a verbatim copy of `#[tauri::command]`; the return type is deduced as `auto`, so you cannot write `-> T`.
- **Not compatible with the official `@tauri-apps/api` npm package**: the JS side provides this project's own,
  interface-compatible `window.__TAURI__`; see the wire protocol above and adapt it yourself if needed.
- **`window.open()` and `target="_blank"` are not unified across platforms**: Windows navigates the current
  webview to the requested URL (the navigation handler still decides); macOS and Linux ignore the request, and
  a page-driven download (`a[download]`, `Content-Disposition: attachment`) is only handled by WebView2.
  Pages that need another window should create a second `WebviewWindow`, and files should be written from C++
  (for example through `tauri::system::save_dialog()`).
- **Platform differences in menus/tray/shortcuts**:
  - Window-scoped menus: supported on Windows/Linux (`Window::set_menu` / JS `win.setMenu`); macOS
    menus are inherently app-level, so the window-scoped API returns `Error::unsupported`.
  - Windows menu accelerators are registered as window accelerators (`TranslateAccelerator`), but
    `Cmd/Win` combinations cannot be expressed with Win32 ACCEL and need `global_shortcut` instead.
  - Linux global shortcuts: X11 sessions use `XGrabKey`; Wayland goes through xdg-desktop-portal
    `GlobalShortcuts`, which requires the desktop to provide a portal backend (GNOME/KDE, etc.). When neither is
    available it returns `Error::unsupported`; the portal has no unbind API, so unregistering only removes the
    callback and the binding is released when the session closes.
  - The Linux tray prefers AppIndicator (which needs a StatusNotifierWatcher from the desktop);
    when it is not installed or there is no host it falls back to the deprecated `GtkStatusIcon`, which may not
    show up under Wayland.
  - Tray click events only fire on macOS when there is no menu (with a menu, a click opens the menu).
- **Platform differences**:
  - Windows transparent windows are best-effort (layered window + WebView2 background color); full cut-outs
    still need DWM customization; disabling DevTools is a no-op (WebView2 exposes no API to close them).
  - macOS has no public API to open/close DevTools programmatically, so `open_devtools()` enables
    `inspectable` and suggests right-clicking to inspect an element; `native_handle()` returns `NSWindow*`.
  - On Linux, window move/always-on-top are constrained by the compositor under Wayland; transparent
    backgrounds and printing depend on the GTK/WebKit versions.
- **No code signing or notarization**: Windows SmartScreen / macOS Gatekeeper will warn; there is no AppImage.
- **Update installation means "launch the system installer"**: Windows supports silent installation via NSIS `/S`
  and MSI `/qn`; macOS/Linux hand it to the system installer and do not replace `.app`/AppImage in place.

## Roadmap

1. Linux AppImage packaging, plus code signing and notarization on Windows/macOS.
2. An optional `@tauri-apps/api` compatibility layer.
3. Capabilities enhancements: platform/remote filtering, gating of app commands, symlink safety for fs scopes.

---

## License

This project is dual-licensed under **MIT OR Apache-2.0**, consistent with upstream Tauri:

- [LICENSE-MIT](LICENSE-MIT)
- [LICENSE-APACHE](LICENSE-APACHE)

The API design, `tauri.conf.json` fields and IPC naming reference and pay tribute to
[Tauri](https://github.com/tauri-apps/tauri) (MIT OR Apache-2.0).
This project is an independent implementation and does not copy Tauri's Rust source code.
