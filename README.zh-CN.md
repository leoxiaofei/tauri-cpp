# tauri-cpp

**简体中文** | [English](README.md)

[![CI](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/ci.yml)
[![Lint](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/lint.yml/badge.svg)](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/lint.yml)
[![License: MIT OR Apache-2.0](https://img.shields.io/badge/license-MIT%20OR%20Apache--2.0-blue.svg)](LICENSE)

> 用 C++17 把 [Tauri](https://github.com/tauri-apps/tauri) 的应用框架重新实现了一遍：
> 同样的 `Builder` / `AppHandle` / `WebviewWindow` / `Command` / `Event` 心智模型，
> 底层换成 **Windows (Win32 + WebView2)**、**macOS (AppKit + WKWebView)**、
> **Linux (GTK3 + WebKitGTK)**，工程用 CMake 管理。

`tauri-cpp` 是一个**跨平台桌面应用框架**：C++ 写业务逻辑与命令，前端仍然用 HTML/CSS/JavaScript。
它复刻了 Rust 版 Tauri 的核心 API 形状（`tauri::Builder`、`tauri::AppHandle`、
`tauri::WebviewWindow`、`TAURI_COMMAND`、`emit/listen`、`tauri.conf.json`），
并保持了与 Tauri 一致的「前端 → IPC → 命令 → 响应」调用链路。

| 平台 | 窗口 | WebView | IPC 传输 |
| --- | --- | --- | --- |
| Windows 10/11 x64 | Win32 | Microsoft Edge WebView2 | `chrome.webview.postMessage` ↔ `PostWebMessageAsJson` |
| macOS 11+ (arm64/x86_64) | AppKit `NSWindow` | `WKWebView` | `webkit.messageHandlers.tauri` ↔ `evaluateJavaScript(receiveJson)` |
| Linux (X11/Wayland) | GTK3 `GtkWindow` | WebKitGTK 4.1 | `webkit.messageHandlers.tauri` ↔ `evaluateJavaScript(receiveJson)` |

- **标准**：C++17（macOS 后端为 Objective-C++）
- **构建**：CMake ≥ 3.21；Windows: MSVC + Ninja；macOS: Xcode CLT + Ninja；Linux: GCC/Clang + GTK3/WebKitGTK
- **依赖**：6 个 git submodule（yyjson / spdlog / asio / doctest / tl::expected / ed25519）+ 平台 WebView SDK
- **许可**：MIT OR Apache-2.0

---

## 目录

- [特性](#特性)
- [架构](#架构)
- [目录结构](#目录结构)
- [环境要求](#环境要求)
- [构建](#构建)
- [快速开始](#快速开始)
- [在其它工程里使用](#在其它工程里使用)
- [权限（Capabilities / ACL）](#权限capabilities--acl)
- [JavaScript API](#javascript-api)
- [与 Rust Tauri 的 API 对照](#与-rust-tauri-的-api-对照)
- [性能](#性能)
- [测试](#测试)
- [打包](#打包)
- [第三方依赖](#第三方依赖)
- [已知限制](#已知限制)
- [路线图](#路线图)
- [许可证](#许可证)

---

## 特性

| 能力 | 状态 | 说明 |
| --- | --- | --- |
| 三平台运行时 | ✅ | Win32 + WebView2 / AppKit + WKWebView / GTK3 + WebKitGTK 4.1，核心层完全共享 |
| `tauri::Builder` 应用构建 | ✅ | `invoke_handler` / `setup` / `manage` / `plugin` / `on_window_event` / `on_page_load` / 自定义协议 |
| 命令系统 | ✅ | `TAURI_COMMAND`、`TAURI_ASYNC_COMMAND`、`TAURI_COMMAND_NO_ARGS`；参数按名字从 JSON 反序列化 |
| 参数注入 | ✅ | `tauri::State<T>`、`tauri::AppHandle`、`tauri::WebviewWindow`、`tauri::Request` 自动注入 |
| 托管状态 | ✅ | 类型索引 + `shared_mutex`，异步命令可安全访问 |
| 事件系统 | ✅ | `emit` / `emit_to` / `listen` / `once` / `unlisten`，C++ 与 JS 双向，目标过滤 |
| 窗口管理 | ✅ | 创建/关闭、尺寸/位置、置顶、全屏、最大化/最小化、装饰、主题、DPI、居中、拖拽 |
| 多窗口 | ✅ | 每窗口独立 WebView 实例；Windows 共享一个 WebView2 环境 |
| 资源协议 | ✅ | Windows `https://tauri.localhost/`（WebResourceRequested）；macOS/Linux `tauri://localhost/`（WKURLSchemeHandler / WebKit URI scheme） |
| 自定义协议 | ✅ | `Builder::register_uri_scheme_protocol`：Windows `https://<scheme>.localhost/`，macOS/Linux `<scheme>://localhost/` |
| 前端初始化脚本 | ✅ | 文档创建前注入 `core.js` / `api.js` / 插件脚本 / 每个窗口的 label 元数据 |
| 异步运行时 | ✅ | asio `thread_pool`，`TAURI_ASYNC_COMMAND` + `async_runtime::spawn` |
| 路径 API | ✅ | Windows 已知文件夹；macOS `~/Library/*`；Linux XDG 目录 |
| 资源内嵌工具 | ✅ | `tauri_asset_embed`（CMake 工具）把前端目录与配置嵌入为 C++ 源码 |
| 内置插件 | ✅ | `fs` / `dialog` / `clipboard` / `shell`，命令名为 `plugin:<name>\|<cmd>`，JS 侧有同名 API |
| 自动更新 | ✅ | `updater` 插件：manifest 检查、ed25519(minisign) 签名校验、下载并启动平台安装包；HTTP 走 WinHTTP/NSURLSession/libcurl |
| 权限（Capabilities） | ✅ | Tauri v2 风格 capability：窗口级命令白名单 + fs 路径 `allow`/`deny` scope；`capabilities/*.json` 自动加载 |
| 打包 | ✅ | CPack：Windows NSIS+ZIP、macOS DMG+tar.gz、Linux deb+tar.gz，CI 自动产包 |
| 应用菜单栏 | ✅ | 三平台原生菜单栏；支持窗口级菜单（Windows/Linux，macOS 仅应用级）；`on_menu_event` + JS `menu` 事件 |
| 系统托盘 | ✅ | Windows `Shell_NotifyIcon`、macOS `NSStatusItem`、Linux AppIndicator（无则回退 `GtkStatusIcon`），支持菜单与点击事件 |
| 全局快捷键 | ✅ | Windows `RegisterHotKey`、macOS Carbon Hot Key、Linux X11 `XGrabKey`；Wayland 通过 xdg-desktop-portal GlobalShortcuts |


---

## 架构

```
┌──────────────────────────── 你的 C++ 应用 ────────────────────────────┐
│  main()                                                               │
│   ├─ tauri::Context::from_config_file("tauri.conf.json")             │
│   ├─ tauri::Builder().invoke_handler(generate_handler<...>())          │
│   │        .manage(Counter{})                                         │
│   │        .setup(...).on_page_load(...)                              │
│   └─ builder.run(context) ─────────────►  App::run()  ──► 平台事件循环   │
└───────────────────────────────────────────────────────────────────────┘
                                   │
        ┌──────────────────────────┼──────────────────────────┐
        ▼                          ▼                          ▼
  CommandRegistry             AppCore / StateManager      Listeners
  （命令名 → 函数指针）        （窗口表、事件订阅、资产）      （C++ 事件回调）
        │                          │                          │
        └───────────────► WebviewCore（每窗口一个）◄───────────┘
                                   │
        ┌──────────────────────────┼───────────────────────────────┐
        ▼                          ▼                               ▼
  Windows: WindowImpl      macOS: WindowImpl              Linux: WindowImpl
  (HWND / DPI / 主题)      (NSWindow / AppKit)            (GtkWindow)
        │                          │                               │
        ▼                          ▼                               ▼
  WebViewHost (WebView2)   WebViewHost (WKWebView)        WebViewHost (WebKitGTK)
```

**一次 `invoke` 的完整链路**：

1. 前端 `await window.__TAURI__.invoke('greet', { name: 'Tauri' })`；
2. `core.js` 分配两个回调 id（成功/失败），把 `{cmd, callbackId, errorId, payload}` 序列化；
3. 通过平台通道发送：WebView2 `postMessage`，WKWebView/WebKitGTK `webkit.messageHandlers.tauri.postMessage`；
4. `AppCore::handle_ipc_message()` 用 yyjson 解析，构造 `CommandContext`；
5. `CommandRegistry::invoke()` 命中 `CommandEntry`（`unordered_map<string_view>`，查找不分配内存）；
6. 命令包装层按参数名解码 JSON，注入 `State<T>` / `AppHandle` / `WebviewWindow`；
7. 返回值由 `JsonWriter` 直接序列化，拼成 `{"type":"response","id":..,"ok":true,"data":...}`；
8. Windows 用 `PostWebMessageAsJson`；macOS/Linux 执行
   `window.__TAURI_INTERNALS__.receiveJson("<json>")`，`core.js` 调 `runCallback` 完成 Promise。

所有主线程任务都进入 `EventLoop` 的延迟队列（Windows: `PostMessage` + `WM_APP`；
macOS: `dispatch_async(main_queue)`；Linux: `g_idle_add`），
**不会在 WebView 事件回调里重入脚本执行或消息投递**——这是三个 WebView 引擎共同的约束。

更细的设计说明见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

---

## 目录结构

```
tauri-cpp/
├─ CMakeLists.txt                 顶层工程（按平台选择后端）
├─ cmake/
│  ├─ TauriDependencies.cmake     submodule 依赖（yyjson/spdlog/asio/doctest/expected）
│  ├─ WebView2.cmake              WebView2 SDK（NuGet 下载 + 缓存，仅 Windows）
│  ├─ EmbedScripts.cmake          把 js/*.js 生成为 C++ raw string
│  └─ EmbedAssets.cmake           把前端目录嵌入为 C++ 资源表
├─ include/tauri/                 公共头文件（应用开发者只需要 include 这一层）
│  ├─ tauri.hpp                   伞头文件
│  ├─ app.hpp / command.hpp / event.hpp / ipc.hpp / json.hpp
│  ├─ window.hpp / webview.hpp / webview_window.hpp
│  ├─ config.hpp / state.hpp / plugin.hpp / assets.hpp / path.hpp / async.hpp / dpi.hpp
│  └─ detail/                     预处理器与参数解码细节
├─ src/
│  ├─ core/                       平台无关核心（JSON、命令、事件、IPC、配置、资产）
│  │  ├─ path_win32.cpp           Windows 已知文件夹
│  │  └─ path_posix.cpp           macOS/Linux XDG & Library 目录
│  └─ runtime/
│     ├─ runtime_common.hpp       三平台共享的窗口/WebView 选项与平台工具声明
│     ├─ win32/                   Win32 事件循环、窗口、WebView2 宿主
│     ├─ macos/                   NSApplication/NSWindow + WKWebView（Objective-C++）
│     └─ linux/                   GTK3 + WebKitGTK
├─ js/                            core.js（IPC 桥，自动检测三种传输）+ api.js
├─ tools/asset_embed.cpp          前端资源内嵌工具
├─ examples/hello/                可运行的示例应用（含 --self-test 端到端测试）
├─ tests/                         doctest 单元测试
├─ bench/                         C++ 基准 + Rust serde_json 基准（Windows）
├─ scripts/                       构建脚本（build.ps1 / build.sh）、依赖引导、参考源码抓取
└─ .github/workflows/             CI（三平台）/ 基准 / 代码格式工作流
```

---

## 环境要求

| 组件 | 版本 | 说明 |
| --- | --- | --- |
| **Windows** | 10 1809+ / 11 x64 | MSVC 2022+（v143），WebView2 Runtime（Win11 自带） |
| **macOS** | 11+ | Xcode Command Line Tools（clang + SDK），WKWebView 系统自带 |
| **Linux** | 发行版较新即可 | GCC 11+/Clang 14+，`libgtk-3-dev`、`libwebkit2gtk-4.1-dev`、`libcurl4-openssl-dev`、`libx11-dev`、`libayatana-appindicator3-dev`（可选）、`pkg-config`、`dpkg-deb`（打包） |
| CMake | ≥ 3.21 | |
| Ninja | ≥ 1.10 | 可选，脚本优先使用；也可用 Make/VS 生成器 |
| Git | 任意 | 需要初始化 submodule |
| WebView2 SDK | 1.0.3351.48 | 仅 Windows，CMake 自动从 NuGet 下载，可用 `-DTAURI_WEBVIEW2_SDK_DIR=` 指向离线目录 |
| Rust（仅基准对照） | 1.66+ | `bench/rust_baseline` 需要；不构建基准可不装 |

Linux 依赖安装（Debian/Ubuntu）：

```bash
sudo apt-get install -y build-essential cmake ninja-build pkg-config \
     libgtk-3-dev libwebkit2gtk-4.1-dev libcurl4-openssl-dev libx11-dev libayatana-appindicator3-dev
# 无桌面的机器上跑 GUI 测试还需要： xvfb
```

---

## 构建

### Windows

```powershell
git submodule update --init --recursive
pwsh -File scripts/build.ps1 -BuildType Release -RunTests
.\build\examples\hello\HelloTauri.exe
```

### macOS / Linux

```bash
git submodule update --init --recursive
./scripts/build.sh Release          # 构建 + ctest
./scripts/build.sh Debug --gui      # 额外跑真实 WebView 的端到端自测
                                    # Linux 会自动套 xvfb-run
```

手工构建（任意平台）：

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DTAURI_BUILD_TESTS=ON -DTAURI_BUILD_EXAMPLES=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

可选开关：

| 选项 | 默认 | 作用 |
| --- | --- | --- |
| `TAURI_BUILD_TESTS` | ON | 构建 `tauri_tests` |
| `TAURI_BUILD_EXAMPLES` | ON | 构建 `HelloTauri` |
| `TAURI_BUILD_BENCHMARKS` | OFF | 构建 `tauri_bench`（目前仅 Windows） |
| `TAURI_ENABLE_GUI_TESTS` | OFF | 把 `HelloTauri --self-test` 注册进 CTest（需要显示环境） |
| `TAURI_WARNINGS_AS_ERRORS` | OFF | MSVC `/WX` / GCC `-Werror` |
| `TAURI_WEBVIEW2_SDK_DIR` | 空 | Windows 离线 SDK 目录（包含 `build/native/include`） |

> 首次 Windows configure 会从 nuget.org 下载约 8.5 MB 的 WebView2 SDK，之后走
> `build/_deps/webview2` 缓存。CI 中该目录被 `actions/cache` 缓存。

---

## 快速开始

最小可运行应用（完整版见 [examples/hello/src/main.cpp](examples/hello/src/main.cpp)）：

```cpp
#include <tauri/tauri.hpp>

struct Counter { int value = 0; };

// 同步命令：参数按名字从 JS payload 反序列化
TAURI_COMMAND(greet, (std::string, name)) {
  return std::string("Hello, ") + name + "! (from C++17)";
}

// 异步命令：跑在 asio 线程池，响应回到主线程
TAURI_ASYNC_COMMAND(add_numbers, (int, a), (int, b)) { return a + b; }

// 注入托管状态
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
         .run(*context);   // 阻塞直到退出
  return 0;
}
```

对应的 `tauri.conf.json`（与 Tauri v2 字段一致）：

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

前端（`frontend/index.html` 中任意脚本）：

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

`Context::from_config_file` 会按 `build.frontendDist`（相对配置文件）加载前端目录；
也可以用 `Context::from_json(json).set_assets_directory(dir)` 或
`AssetResolver::from_table(&embedded_assets)` 走内存资源（示例默认内嵌，产物单文件可分发）。

---

## 在其它工程里使用

把仓库加为 git 子模块，用 `add_subdirectory()` 引进来：

```cmake
set(TAURI_BUILD_TESTS OFF)          # tauri-cpp 不是顶层工程时，示例、测试、打包默认都不构建
add_subdirectory(third_party/tauri-cpp)

add_executable(my_app src/main.cpp)
target_link_libraries(my_app PRIVATE tauri)
```

- **共用的依赖直接复用**：宿主工程里已经有 `spdlog::spdlog`、`asio::asio`（或 `asio`）、`doctest::doctest`
  目标时，tauri-cpp 直接链接它们，不再自己编一份，对应的 `tauri-cpp/third_party/` 子模块也就不需要初始化。
  头文件路径和编译定义由宿主决定，整个程序只有一份头文件。
- **没有配置窗口时不再自动建 `main` 窗口**（前提是也没有前端资源）：`app.windows` 为空且既没有内嵌资源、
  也没有 `frontendDist` / `devUrl` 时，应用启动时没有任何窗口，可以在 `setup` 里用 `WebviewWindowBuilder`
  按自己的需要建窗口（比如包着一个本机 HTTP 服务）。有前端资源时仍会自动建一个 `main` 窗口。
- **不覆盖宿主的 logger**：应用在构建 App 之前装好了自己的 spdlog 默认 logger 时，`tauri::init_logger()`
  不再把它换成只写控制台的 `tauri` logger，而是沿用宿主的，日志级别也不动；没有宿主 logger 时行为同前。
- **给 C++ 代码用的平台服务**在 `<tauri/system.hpp>`：`tauri::system::open()`（系统浏览器）、
  `tauri::system::save_dialog()`、`tauri::system::message_box()`。它们和 `shell`、`dialog` 插件是同一份实现，
  给 IPC 之外的代码用，比如 `on_navigation` 的处理函数：

```cpp
auto window = tauri::WebviewWindowBuilder::create(app.core(), "main", tauri::WebviewUrl::external(url))
    .on_navigation([](const std::string& target) {
      if (target.rfind("https://", 0) == 0 && !is_mine(target)) {
        tauri::system::open(target);   // 站外链接交给系统浏览器
        return false;
      }
      return true;
    })
    .build();
```

- **内嵌前端目录**：`include(EmbedAssets)` 后调用
  `tauri_embed_assets(<target> INPUT <dir> OUTPUT <file.cpp>)`。工具就在这个 CMake 模块旁边找，`INPUT`
  下任意文件变了都会重新生成；字节按 16 进制字符串字面量输出（几 MB 的资源用初始化列表要编几十分钟，
  字符串字面量只要几秒）。

---

## 权限（Capabilities / ACL）

Tauri v2 风格的 capability：按窗口授予命令，并可用路径 glob 限制 `fs` 能访问的目录。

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

也可以把 capability 放在 `capabilities/*.json`：没有在 `app.security.capabilities`
里显式列出 identifier 时全部自动启用；显式列出时只启用列出的那几个（同时仍支持
内联对象与 identifier 混用）。

语义：

- **未配置任何 capability** → ACL 不启用，所有命令可用（向后兼容）。
- **配置后**：插件/核心命令必须被某个 `windows` 匹配的 capability 显式授予；
  应用自定义命令默认允许（与 Tauri v2 一致）。
- 权限标识符：`<plugin>:default`、`<plugin>:allow-<command>`、
  `core:<module>:default`、`core:<module>:allow-<command>`、`*`。
  权限名用 kebab-case（`allow-read-text-file`），内部会与 snake_case 命令名归一化。
- `windows` 为窗口 label 数组，`"*"` 表示全部窗口。
- **fs scope**：权限对象可带 `allow` / `deny` 路径数组；路径变量支持
  `$APPDATA`、`$APPCONFIG`、`$APPLOCALDATA`、`$APPCACHE`、`$APPLOG`、`$TEMP`、
  `$HOME`、`$DESKTOP`、`$DOCUMENT`、`$RESOURCE`、`$EXE`、`$CURRENT`。
  `*` 不跨目录，`**` 跨目录；`deny` 优先。
- 被拒绝时前端收到明确的错误：
  - `command \`...\` is not allowed by the application capabilities`
  - `path \`...\` is outside the allowed fs scope`

限制（与 Tauri 完整 ACL 的差距）：没有 remote URL / platform 过滤、没有 IPC
isolation，也不对应用命令做门禁；fs scope 是词法路径匹配（symlink 需自行避免）。

## JavaScript API

框架在文档创建前注入两个脚本（源码见 [js/core.js](js/core.js)、[js/api.js](js/api.js)）：

| 全局对象 | 内容 |
| --- | --- |
| `window.__TAURI_INTERNALS__` | `invoke`、`transformCallback`、`unregisterCallback`、`runCallback`、`receive`、`receiveJson`、`metadata.currentWindow.label` |
| `window.__TAURI__` | `invoke`、`listen`、`once`、`emit`、`emitTo`、`app`、`path`、`window`、`webview` |

`core.js` 自动检测宿主通道：`window.chrome.webview`（WebView2）或
`window.webkit.messageHandlers.tauri`（WKWebView / WebKitGTK）。

### 窗口 API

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

### 插件 API

```js
const { fs, dialog, clipboard, shell } = window.__TAURI__;

// fs：路径可以是绝对路径，或用 baseDir 指定 Tauri 基目录
await fs.writeTextFile('notes.txt', 'hello', { baseDir: 'AppData' });
const text = await fs.readTextFile('notes.txt', { baseDir: 'AppData' });
const entries = await fs.readDir('', { baseDir: 'AppData' }); // [{name,path,isFile,isDirectory,size}]
await fs.mkdir('cache/sub', { baseDir: 'AppCache', recursive: true });
await fs.rename('a.txt', 'b.txt', { baseDir: 'Temp' });
await fs.copy('a.txt', 'c.txt', { baseDir: 'Temp' });
const meta = await fs.metadata('notes.txt', { baseDir: 'AppData' });
await fs.remove('notes.txt', { baseDir: 'AppData' });

// dialog：原生文件/消息对话框（filters 语法 "Images:png,jpg;Text:txt,md"）
const files = await dialog.open({ title: 'Pick images', filters: 'Images:png,jpg', multiple: true });
const target = await dialog.save({ defaultPath: 'export.txt' });
await dialog.message('Done', 'Export finished', 'info');

// clipboard / shell
await clipboard.writeText('copied');
const copied = await clipboard.readText();
await shell.open('https://example.com');

// 菜单：点击菜单项会同时触发 C++ 回调与 JS 的 "menu" 事件
window.__TAURI__.listen('menu', (event) => console.log(event.payload)); // {id, source, window?}
await window.__TAURI__.menu.click('custom-action'); // 便于自动化/自定义触发器

// 窗口级菜单（Windows/Linux；macOS 抛 unsupported）
const win = window.__TAURI__.window.getCurrent();
await win.setMenu([{ id: 'win-action', text: 'Window Action' }]);
await win.removeMenu();
```

对应 C++ 侧：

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

运行时也可以调用 `app.set_menu(...)`、`app.show_menu()`、`app.hide_menu()`、
`app.tray_by_id("main").set_tooltip("...")`、`app.register_global_shortcut(...)`。

### 更新器

`plugins.updater` 配置（与 Tauri 的 updater 配置形状一致）：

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

服务端返回 `latest.json`（Tauri 格式）：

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

使用：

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
// 或者直接使用核心 API：
tauri::Updater updater(tauri::updater_config_from_app(app));
if (auto update = updater.check(); update && update->has_value()) {
  auto package = updater.download_and_verify(**update);   // 校验 minisign 签名
  if (package) tauri::detail::install_update_package(*package);
}
```

签名使用标准 `minisign` 工具生成：

```bash
minisign -G -p pub.key -s sec.key          # 生成密钥（pubkey 填入配置）
minisign -S -s sec.key -m HelloTauri_0.2.0_x64-setup.exe
# 把 .minisig 的内容作为 platform 条目的 signature 字段
```

更新器支持 `Ed`（BLAKE2b 预哈希）与 `ED`（旧式）两种 minisign 签名，并校验
trusted comment 的全局签名；`file://` endpoint 可用于离线/测试。

### IPC 线协议（可与其它前端/宿主互通）

| 方向 | 报文 |
| --- | --- |
| JS → C++ | `{"cmd":"greet","callbackId":1,"errorId":2,"payload":{...}}`（字符串） |
| C++ → JS 成功 | `{"type":"response","id":1,"ok":true,"data":<返回值 JSON>}` |
| C++ → JS 失败 | `{"type":"response","id":2,"ok":false,"data":<错误 JSON>}` |
| C++ → JS 事件 | `{"type":"event","event":"...","payload":<JSON>,"ids":[listener ids]}` |

Windows 通过 `PostWebMessageAsJson` 投递；macOS/Linux 通过执行
`window.__TAURI_INTERNALS__.receiveJson(<字符串字面量>)` 投递（与 Tauri 的
`eval` 回退路径同构）。

内置命令命名与 Tauri v2 对齐：`plugin:event|listen`、`plugin:window|set_title`、
`plugin:webview|eval`、`plugin:app|version`、`plugin:path|resolve` 等。

---

## 与 Rust Tauri 的 API 对照

| Rust (`tauri`) | C++ (`tauri`) | 说明 |
| --- | --- | --- |
| `tauri::Builder::default()` | `tauri::Builder()` | |
| `.invoke_handler(tauri::generate_handler![greet])` | `.invoke_handler(tauri::generate_handler<greet>())` | 宏生成命令结构体 |
| `#[tauri::command] fn greet(name: String) -> String` | `TAURI_COMMAND(greet, (std::string, name)) { ... }` | 参数名即 JSON 字段 |
| `async fn` + `.await` | `TAURI_ASYNC_COMMAND(...)` | 跑在 asio 线程池 |
| `tauri::State<'_, T>` | `tauri::State<T>` | 传值句柄，内部是指针 |
| `tauri::AppHandle` | `tauri::AppHandle` | 可拷贝句柄 |
| `tauri::WebviewWindow` | `tauri::WebviewWindow` | |
| `app.emit("x", payload)` | `app.emit("x", payload)` | 模板自动序列化 |
| `app.listen("x", handler)` | `app.listen("x", handler)` | 返回 `EventId` |
| `EventTarget::any()/app()/window(label)` | `EventTarget::any()/app()/window(label)` | 同义 |
| `tauri::Manager::manage` / `state` | `Builder::manage` / `AppHandle::state<T>()` | |
| `tauri::plugin::Plugin` | `tauri::Plugin`（`name/initialize/commands/initialization_script`） | |
| `tauri.conf.json` | 同一份 `tauri.conf.json` | 字段名保持一致 |
| `WebviewUrl::App(PathBuf)` | `WebviewUrl::app("index.html")` | |
| `tauri::ipc::InvokeError` | `tauri::InvokeError` + 抛异常 | 异常被命令包装层捕获并序列化 |
| `Result<T, tauri::Error>` | `tauri::Result<T>`（`tl::expected`） | 命令内部也可直接 `throw tauri::Error` |
| `serde_json::Value` | `tauri::Json` / `tauri::JsonRef` | 零拷贝只读视图 |
| `#[derive(Serialize, Deserialize)]` | `TAURI_JSON_CODEC(Type, (json_key, member), ...)` | 字段名映射 |
| `WebviewUrl::App` 的 origin | Win: `https://tauri.localhost/`；mac/Linux: `tauri://localhost/` | 与 Tauri 平台约定一致 |

---

## 性能

「性能不低于 Rust 实现」是硬指标，所以仓库里放了两套**同构基准**：
`bench/rust_baseline`（serde_json）与 `bench/bench_ipc.cpp`（tauri-cpp + yyjson + 命令注册表）。
两边使用相同的 payload、相同的迭代次数、相同的 warmup（50,000 次）。

**环境**：Intel Core Ultra 7 265K / Windows 11 Pro 28000 / MSVC 19.51 Release (`/O2`) /
rustc 1.100.0 Release / serde_json 1.0.157。C++ 取 5 次运行中的最好成绩，Rust 为同轮单次。

| 基准 | 迭代 | Rust (serde_json) | C++ (yyjson) | 加速比 |
| --- | ---: | ---: | ---: | ---: |
| `json_decode`：解析 payload + 读 4 个字段 | 1,000,000 | 841.9 ns/op | **177.5 ns/op** | **4.74×** |
| `json_encode`：构造并序列化响应对象 | 1,000,000 | 342.2 ns/op | **255.4 ns/op** | **1.34×** |
| `command_dispatch`：解析 IPC 报文 + 参数解码 + 调用命令 + 序列化响应 | 500,000 | 1248.4 ns/op | **519.0 ns/op** | **2.41×** |

macOS / Linux 上的 C++ 绝对性能（同构基准，3 次运行取最好）：

| 平台 | 机器 / 编译器 | `json_decode` | `json_encode` | `command_dispatch` |
| --- | --- | ---: | ---: | ---: |
| macOS | Apple M6 / Clang 21.0.0，macOS 27.2.1 | 98.9 ns | 130.1 ns | 252.2 ns |
| Linux | Xeon D-1581 @ 1.80 GHz / GCC 13.3.0，Linux Mint 22.3 | 363.8 ns | 639.1 ns | 1078.9 ns |

> Linux 测试机主频较低，数字只用于说明后端没有额外开销；Rust baseline 需要 cargo，
> 目前只在 Windows 上做了同机对比。

复现（三平台通用）：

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

# Rust baseline（需要 cargo）
cd bench\rust_baseline
cargo run --release --locked
```

CI 的 Release 任务会在三个平台运行 C++ 基准并上传 `bench-results-<os>` artifact。

核心层（JSON/IPC/事件/命令）是三平台共享的，macOS/Linux 后端不引入额外的 IPC 解析开销。

设计上为性能做的取舍：

- **yyjson + 零拷贝视图**：解析一次 JSON 文本，`JsonRef` 只在文档内偏移，不做 DOM 拷贝；
  yyjson 原地反转义，字符串直接 `string_view`。
- **无中间的 serde `Value`**：命令参数直接按名字从解析树解码到目标类型。
- **命令表用 `unordered_map<string_view, fn>`**：命令名是编译期字面量，查找零分配。
- **响应用 `JsonWriter` 直接写**：没有“先建 DOM 再序列化”的两遍开销；`RawJson` 可整段透传。
- **事件批量投递**：同一次 `emit` 按窗口聚合 listener id，只发一条消息。

> 说明：两组基准都是「单机单次」数据，Rust 侧使用 `serde_json::Value` 的常规用法
> （未手写 `Deserialize`），C++ 侧走的是框架真实的注册表分发路径。
> 数字用于说明数量级，不构成跨机器承诺。基准源码与原始 JSON 结果在
> `bench/` 与 `bench/rust_baseline/results.json` 中。

---

## 打包

仓库内置 CPack 配置（[cmake/TauriPackaging.cmake](cmake/TauriPackaging.cmake)），默认随 example 启用
（`-DTAURI_ENABLE_PACKAGING=ON`，可关闭）：

```powershell
# Windows
pwsh scripts/package.ps1 -BuildDir build -BuildType Release

# macOS / Linux
./scripts/package.sh build Release

# 或者直接走 CMake
cmake --build build --target package
```

产物在 `build/packages/`：

| 平台 | 产物 | 说明 |
| --- | --- | --- |
| Windows | `HelloTauri-<version>-win64.exe`（NSIS）+ `.zip` | 未安装 NSIS 时退化为 `.zip`；NSIS 安装器支持静默 `/S` |
| macOS | `HelloTauri-<version>-Darwin.dmg`（内含 `HelloTauri.app`）+ `.tar.gz` | app bundle 带 `Info.plist` 与 `HelloTauri.icns` |
| Linux | `hellotauri_<version>_amd64.deb` + `.tar.gz` | 安装到 `/usr/bin`，附带 `.desktop` 与 hicolor 图标 |

CI 的 Release 任务会自动产包并上传三个 artifact：`hello-tauri-windows-package`、
`hello-tauri-macos-package`、`hello-tauri-linux-package`。

打包规则以 HelloTauri 为例：应用自己的 target 参考
[examples/hello/CMakeLists.txt](examples/hello/CMakeLists.txt) 的 `install()` 规则即可。
Linux 包的运行时依赖写在 `CPACK_DEBIAN_PACKAGE_DEPENDS`（GTK3、WebKitGTK 4.1、libcurl、X11、AppIndicator）。
当前没有代码签名/公证（macOS Gatekeeper 与 Windows SmartScreen 会提示），也没有 AppImage。

## 测试

```bash
# 单元测试（62 个用例；Windows 364 条断言）
ctest --test-dir build --output-on-failure
# 或直接运行
./build/tests/tauri_tests
```

真实 WebView 端到端测试（创建窗口、加载内嵌页面、14 步命令/事件/窗口/插件/菜单/窗口菜单/更新器/权限调用后退出）：

```bash
# Linux（无桌面环境）
xvfb-run -a ./build/examples/hello/HelloTauri --self-test
# macOS / Windows
./build/examples/hello/HelloTauri --self-test
```

也可把 GUI 测试注册进 CTest：`-DTAURI_ENABLE_GUI_TESTS=ON`（Linux 下会自动套 `xvfb-run`）。

| 测试 | 覆盖内容 | Windows | macOS | Linux |
| --- | --- | --- | --- | --- |
| `test_json` | 解析/序列化、转义、数组/对象、`Codec`、`TAURI_JSON_CODEC`、错误路径 | ✅ | ✅ | ✅ |
| `test_core` | 配置解析、状态、事件目标/`once`、命令分发（同步/异步/注入/错误） | ✅ | ✅ | ✅ |
| `test_assets` | MIME、百分号解码、内存资源表、目录资源、路径穿越防护 | ✅ | ✅ | ✅ |
| `test_path` | App 目录、系统目录、相对路径解析、非法目录 | ✅ | ✅ | ✅ |
| `hello --self-test` | 窗口创建、资源协议、IPC、命令、状态、事件、窗口 API 全链路 | ✅ | ✅ | ✅ (xvfb) |

实测输出（三平台一致）：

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

## 第三方依赖

被链接进产物的库全部通过 **git submodule** 固定到 release tag（`.gitmodules`）：

| 库 | 版本 | 许可 | 用途 |
| --- | --- | --- | --- |
| [yyjson](https://github.com/ibireme/yyjson) | 0.13.0 | MIT | JSON 解析/序列化（性能核心） |
| [spdlog](https://github.com/gabime/spdlog) | 1.17.0 | MIT | 日志 |
| [asio](https://github.com/chriskohlhoff/asio) | 1.39.0 | BSL-1.0 | 异步线程池、主线程投递 |
| [doctest](https://github.com/doctest/doctest) | 2.5.3 | MIT | 单元测试 |
| [tl::expected](https://github.com/TartanLlama/expected) | 1.3.1 | CC0-1.0 | `tauri::Result<T>`（C++17 无 `std::expected`） |
| [ed25519](https://github.com/orlp/ed25519) | master (`b1f19fa`) | zlib | 更新包 minisign 签名校验 |

平台 SDK（不属于可链接的第三方库，无法用 git submodule 表达）：

| 平台 | 依赖 | 获取方式 |
| --- | --- | --- |
| Windows | Microsoft.Web.WebView2 1.0.3351.48 | CMake 从 NuGet 下载并缓存（`cmake/WebView2.cmake`） |
| macOS | Cocoa / WebKit / QuartzCore | Xcode SDK 系统框架 |
| Linux | GTK3 + WebKitGTK 4.1 + libcurl | 发行版包（`libgtk-3-dev`、`libwebkit2gtk-4.1-dev`、`libcurl4-openssl-dev`），CMake 通过 PkgConfig/find_package 查找 |
| Windows/macOS | WinHTTP / NSURLSession | 系统自带，无需额外依赖 |

选型原则：成熟、跨平台、零/低运行时代价；JSON 与日志是热路径，直接选目前最快的 C 实现。

---

## 已知限制

- **Capabilities 是 Tauri ACL 的子集**：只做命令级 + fs 路径级控制，没有 remote URL /
  platform 过滤、IPC isolation 或逐参数 schema；应用自定义命令默认允许；fs scope 是
  词法路径匹配，symlink 需应用自己规避。
- **`TAURI_COMMAND` 的语法是 C++ 版**：`TAURI_COMMAND(name, (type, arg), ...) { ... }`，
  不是逐字照搬 `#[tauri::command]`；返回值类型由 `auto` 推导，不能写 `-> T`。
- **不兼容官方 `@tauri-apps/api` npm 包**：JS 侧提供的是本项目自带的、接口同名的
  `window.__TAURI__`；线协议见上文，必要时可自行适配。
- **`window.open()` 和 `target="_blank"` 三个平台行为不一致**：Windows 在当前 WebView 里导航到目标地址
  （导航处理函数仍然可以拒绝）；macOS、Linux 忽略这类请求。页面发起的下载（`a[download]`、
  `Content-Disposition: attachment`）也只有 WebView2 会处理。需要新窗口的页面请再建一个 `WebviewWindow`；
  文件请从 C++ 写出（例如配合 `tauri::system::save_dialog()`）。
- **菜单/托盘/快捷键的平台差异**：
  - 窗口级菜单：Windows/Linux 支持（`Window::set_menu` / JS `win.setMenu`），macOS
    的菜单天生是应用级的，窗口级 API 返回 `Error::unsupported`。
  - Windows 菜单 accelerator 会注册为窗口加速键（`TranslateAccelerator`），但
    `Cmd/Win` 组合无法用 Win32 ACCEL 表示，需要改用 `global_shortcut`。
  - Linux 全局快捷键：X11 会话用 `XGrabKey`；Wayland 走 xdg-desktop-portal
    `GlobalShortcuts`，需要桌面提供 portal 后端（GNOME/KDE 等）。两者都不可用时
    返回 `Error::unsupported`；portal 没有 unbind API，注销仅移除回调，会话关闭时解绑。
  - Linux 托盘优先使用 AppIndicator（需要桌面提供 StatusNotifierWatcher）；
    未安装/无宿主时回退到已弃用的 `GtkStatusIcon`，Wayland 下该回退可能不显示。
  - 托盘点击事件在 macOS 上仅在没有菜单时触发（有菜单时点击弹出菜单）。
- **平台差异**：
  - Windows 透明窗口为尽力实现（分层窗口 + WebView2 背景色），完全镂空仍需 DWM 定制；
    DevTools 关闭是 no-op（WebView2 未暴露关闭 API）。
  - macOS 没有公开的“程序化打开/关闭 DevTools” API，`open_devtools()` 会启用
    `inspectable` 并提示右键检查元素；`native_handle()` 返回 `NSWindow*`。
  - Linux 的窗口移动/置顶在 Wayland 下受合成器限制；透明背景与打印依赖 GTK/WebKit 版本。
- **没有代码签名与公证**：Windows SmartScreen / macOS Gatekeeper 会提示；没有 AppImage。
- **更新包安装是“启动系统安装器”**：Windows 支持 NSIS `/S` 与 MSI `/qn` 静默安装，
  macOS/Linux 交给系统安装器，不做 `.app`/AppImage 原地替换。

## 路线图

1. Linux AppImage 打包，以及 Windows/macOS 的代码签名与公证。
2. 可选的 `@tauri-apps/api` 兼容层。
3. Capabilities 增强：platform/remote 过滤、应用命令门禁、fs scope 的 symlink 安全。

---

## 许可证

本项目采用 **MIT OR Apache-2.0** 双许可，与上游 Tauri 保持一致：

- [LICENSE-MIT](LICENSE-MIT)
- [LICENSE-APACHE](LICENSE-APACHE)

API 设计、`tauri.conf.json` 字段与 IPC 命名参考并致敬
[Tauri](https://github.com/tauri-apps/tauri)（MIT OR Apache-2.0）。
本项目为独立实现，未复制 Tauri 的 Rust 源码。









