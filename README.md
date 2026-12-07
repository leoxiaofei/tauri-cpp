# tauri-cpp

[![CI](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/ci.yml)
[![Lint](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/lint.yml/badge.svg)](https://github.com/leoxiaofei/tauri-cpp/actions/workflows/lint.yml)
[![License: MIT OR Apache-2.0](https://img.shields.io/badge/license-MIT%20OR%20Apache--2.0-blue.svg)](LICENSE)

> 用 C++17 把 [Tauri](https://github.com/tauri-apps/tauri) 的应用框架重新实现了一遍：
> 同样的 `Builder` / `AppHandle` / `WebviewWindow` / `Command` / `Event` 心智模型，
> 底层换成 Win32 + Microsoft Edge WebView2，工程用 CMake 管理。

`tauri-cpp` 是一个**桌面应用框架**：C++ 写业务逻辑与命令，前端仍然用 HTML/CSS/JavaScript。
它复刻了 Rust 版 Tauri 的核心 API 形状（`tauri::Builder`、`tauri::AppHandle`、
`tauri::WebviewWindow`、`#[tauri::command]`、`emit/listen`、`tauri.conf.json`），
并保持了与 Tauri 一致的「前端 → IPC → 命令 → 响应」调用链路。

- **平台**：Windows 10/11 x64（Win32 + WebView2）
- **标准**：C++17
- **构建**：CMake ≥ 3.20 + Ninja + MSVC 2022/2026
- **依赖**：5 个 git submodule（yyjson / spdlog / asio / doctest / tl::expected）+ 官方 WebView2 SDK
- **许可**：MIT OR Apache-2.0

---

## 目录

- [特性](#特性)
- [架构](#架构)
- [目录结构](#目录结构)
- [环境要求](#环境要求)
- [构建](#构建)
- [快速开始](#快速开始)
- [JavaScript API](#javascript-api)
- [与 Rust Tauri 的 API 对照](#与-rust-tauri-的-api-对照)
- [性能](#性能)
- [测试](#测试)
- [第三方依赖](#第三方依赖)
- [已知限制](#已知限制)
- [路线图](#路线图)
- [许可证](#许可证)

---

## 特性

| 能力 | 状态 | 说明 |
| --- | --- | --- |
| `tauri::Builder` 应用构建 | ✅ | `invoke_handler` / `setup` / `manage` / `plugin` / `on_window_event` / `on_page_load` / 自定义协议 |
| 命令系统 | ✅ | `TAURI_COMMAND`、`TAURI_ASYNC_COMMAND`、`TAURI_COMMAND_NO_ARGS`；参数按名字从 JSON 反序列化 |
| 参数注入 | ✅ | `tauri::State<T>`、`tauri::AppHandle`、`tauri::WebviewWindow`、`tauri::Request` 自动注入 |
| 托管状态 | ✅ | 类型索引 + `shared_mutex`，异步命令可安全访问 |
| 事件系统 | ✅ | `emit` / `emit_to` / `listen` / `once` / `unlisten`，C++ 与 JS 双向，目标过滤（`Any`/`App`/`Window`/`Webview`/`AnyLabel`） |
| 窗口管理 | ✅ | 创建/关闭、尺寸/位置、置顶、全屏、最大化/最小化、装饰、主题、DPI、居中、拖拽 |
| 多窗口 | ✅ | 每个窗口独立 WebView2 controller，共享一个 WebView2 环境 |
| WebView2 IPC | ✅ | `window.chrome.webview.postMessage`（JS→C++）+ `PostWebMessageAsJson`（C++→JS），不经过 `eval` 字符串拼接 |
| 资源协议 | ✅ | `https://tauri.localhost/` 拦截 `WebResourceRequested`，从内存表或目录读取，MIME 自动推断 |
| 自定义协议 | ✅ | `Builder::register_uri_scheme_protocol`，映射到 `https://<scheme>.localhost/` |
| 前端初始化脚本 | ✅ | 文档创建前注入 `core.js` / `api.js` / 插件脚本 / 每个窗口的 label 元数据 |
| 异步运行时 | ✅ | asio `thread_pool`，`TAURI_ASYNC_COMMAND` + `async_runtime::spawn` |
| 路径 API | ✅ | `path::PathResolver`：AppData/AppConfig/AppLocalData/Desktop/Documents/Resource 等 |
| 资源内嵌工具 | ✅ | `tauri_asset_embed`（CMake 工具）把前端目录嵌入为 C++ 源码 |
| 菜单 / 托盘 / 更新器 / 打包 | ❌ | 见[已知限制](#已知限制) |

---

## 架构

```
┌──────────────────────────── 你的 C++ 应用 ────────────────────────────┐
│  main()                                                               │
│   ├─ tauri::Context::from_config_file("tauri.conf.json")             │
│   ├─ tauri::Builder().invoke_handler(generate_handler<...>())          │
│   │        .manage(Counter{})                                         │
│   │        .setup(...).on_page_load(...)                              │
│   └─ builder.run(context) ─────────────►  App::run()  ──► Win32 消息循环 │
└───────────────────────────────────────────────────────────────────────┘
                                   │
        ┌──────────────────────────┼──────────────────────────┐
        ▼                          ▼                          ▼
  CommandRegistry             AppCore / StateManager      Listeners
  （命令名 → 函数指针）        （窗口表、事件订阅、资产）      （C++ 事件回调）
        │                          │                          │
        └───────────────► WebviewCore（每窗口一个）◄───────────┘
                                   │
                    ┌──────────────┴──────────────┐
                    ▼                             ▼
              Win32 Window                 WebView2 Controller
              (HWND / DPI / 主题)          (导航 / 脚本 / IPC / 资源拦截)
                                                  │
                                                  ▼
                                         前端页面 (HTML/JS/CSS)
                                   window.__TAURI_INTERNALS__ / __TAURI__
```

**一次 `invoke` 的完整链路**（默认路径，无 `eval`）：

1. 前端 `await window.__TAURI__.invoke('greet', { name: 'Tauri' })`；
2. `core.js` 分配两个回调 id（成功/失败），把 `{cmd, callbackId, errorId, payload}` 序列化为字符串；
3. `window.chrome.webview.postMessage(json)` → WebView2 `WebMessageReceived`；
4. `AppCore::handle_ipc_message()` 用 yyjson 解析，构造 `CommandContext`；
5. `CommandRegistry::invoke()` 命中 `CommandEntry`（`unordered_map<string_view>`，查找不分配内存）；
6. 命令包装层按参数名解码 JSON，注入 `State<T>` / `AppHandle` / `WebviewWindow`；
7. 返回值由 `JsonWriter` 直接序列化，拼成 `{"type":"response","id":..,"ok":true,"data":...}`；
8. `PostWebMessageAsJson` 发回页面，`core.js` 调用 `runCallback(id, data)`，Promise resolve。

所有主线程任务都进入 `EventLoop` 的延迟队列（`PostMessage` + `WM_APP`），
**不会在 WebView2 事件回调里重入 `ExecuteScript`/`PostWebMessageAsJson`**，
这是 WebView2 的硬性约束，也是早期调试中最容易踩的坑。

更细的设计说明见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

---

## 目录结构

```
tauri-cpp/
├─ CMakeLists.txt                 顶层工程
├─ cmake/
│  ├─ TauriDependencies.cmake     submodule 依赖（yyjson/spdlog/asio/doctest/expected）
│  ├─ WebView2.cmake              WebView2 SDK（NuGet 下载 + 缓存）
│  ├─ EmbedScripts.cmake          把 js/*.js 生成为 C++ raw string
│  └─ EmbedAssets.cmake           把前端目录嵌入为 C++ 资源表
├─ include/tauri/                 公共头文件（应用开发者只需要 include 这一层）
│  ├─ tauri.hpp                   伞头文件
│  ├─ app.hpp / command.hpp / event.hpp / ipc.hpp / json.hpp
│  ├─ window.hpp / webview.hpp / webview_window.hpp
│  ├─ config.hpp / state.hpp / plugin.hpp / assets.hpp / path.hpp / async.hpp / dpi.hpp
│  └─ detail/                     预处理器与参数解码细节
├─ src/
│  ├─ core/                       平台无关核心（JSON、命令、事件、IPC、配置、资产、路径）
│  └─ runtime/win32/              Win32 事件循环、窗口、WebView2 宿主
├─ js/                            core.js（IPC 桥）+ api.js（window/app/path API）
├─ tools/asset_embed.cpp          前端资源内嵌工具
├─ examples/hello/                可运行的示例应用（含 --self-test 端到端测试）
├─ tests/                         doctest 单元测试
├─ bench/                         C++ 基准 + Rust serde_json 基准（对照）
├─ scripts/                       构建脚本、依赖引导脚本、参考源码抓取脚本
└─ .github/workflows/             CI / 基准 / 代码格式工作流
```

---

## 环境要求

| 组件 | 版本 | 说明 |
| --- | --- | --- |
| Windows | 10 1809+ / 11 | 需要 WebView2 Runtime（Win11 自带，Win10 由 Edge 更新安装） |
| MSVC | VS 2022 或更新（v143+） | 需要「使用 C++ 的桌面开发」工作负载 |
| CMake | ≥ 3.20 | VS 自带或独立安装均可 |
| Ninja | ≥ 1.10 | 可选，脚本默认使用；用 VS 生成器也可以 |
| Git | 任意 | 需要初始化 submodule |
| WebView2 SDK | 1.0.3351.48 | CMake 自动从 NuGet 下载，可用 `-DTAURI_WEBVIEW2_SDK_DIR=` 指向离线解压目录 |
| Rust（仅基准对照） | 1.66+ | `bench/rust_baseline` 需要；不构建基准可不装 |

---

## 构建

```powershell
# 1) 拉取依赖（5 个 submodule，固定到 release tag）
git submodule update --init --recursive

# 2) 一键构建（脚本会导入 vcvars64 环境，再调用 CMake + Ninja）
pwsh -File scripts/build.ps1 -BuildType Release -RunTests

# 3) 运行示例
.\build\examples\hello\HelloTauri.exe
```

手工构建（在 “x64 Native Tools Command Prompt” 中）：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release `
      -DTAURI_BUILD_TESTS=ON -DTAURI_BUILD_EXAMPLES=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

可选开关：

| 选项 | 默认 | 作用 |
| --- | --- | --- |
| `TAURI_BUILD_TESTS` | ON | 构建 `tauri_tests` |
| `TAURI_BUILD_EXAMPLES` | ON | 构建 `HelloTauri` |
| `TAURI_BUILD_BENCHMARKS` | OFF | 构建 `tauri_bench` |
| `TAURI_ENABLE_GUI_TESTS` | OFF | 把 `HelloTauri --self-test` 注册进 CTest（需要桌面会话） |
| `TAURI_WARNINGS_AS_ERRORS` | OFF | `/WX` |
| `TAURI_WEBVIEW2_SDK_DIR` | 空 | 离线 SDK 目录（包含 `build/native/include`） |

> 首次 configure 会从 nuget.org 下载约 8.5 MB 的 WebView2 SDK，之后走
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
`AssetResolver::from_table(&embedded_assets)` 走内存资源。

---

## JavaScript API

框架在文档创建前注入两个脚本（源码见 [js/core.js](js/core.js)、[js/api.js](js/api.js)）：

| 全局对象 | 内容 |
| --- | --- |
| `window.__TAURI_INTERNALS__` | `invoke`、`transformCallback`、`unregisterCallback`、`runCallback`、`metadata.currentWindow.label` |
| `window.__TAURI__` | `invoke`、`listen`、`once`、`emit`、`emitTo`、`app`、`path`、`window`、`webview` |
| `window.chrome.webview` | WebView2 原生通道（框架内部使用） |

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

### IPC 线协议（可与其它前端/宿主互通）

| 方向 | 报文 |
| --- | --- |
| JS → C++ | `{"cmd":"greet","callbackId":1,"errorId":2,"payload":{...}}`（字符串） |
| C++ → JS 成功 | `{"type":"response","id":1,"ok":true,"data":<返回值 JSON>}` |
| C++ → JS 失败 | `{"type":"response","id":2,"ok":false,"data":<错误 JSON>}` |
| C++ → JS 事件 | `{"type":"event","event":"...","payload":<JSON>,"ids":[listener ids]}` |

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

---

## 性能

「性能不低于 Rust 实现」是硬指标，所以仓库里放了两套**同构基准**：
`bench/rust_baseline`（serde_json）与 `bench/bench_ipc.cpp`（tauri-cpp + yyjson + 命令注册表）。
两边使用相同的 payload、相同的迭代次数、相同的 warmup（50,000 次）。

**环境**：Intel Core Ultra 7 265K / Windows 11 Pro 28000 / MSVC 19.51 Release (`/O2`) /
rustc 1.100.0 Release / serde_json 1.0.157。

| 基准 | 迭代 | Rust (serde_json) | C++ (yyjson) | 加速比 |
| --- | ---: | ---: | ---: | ---: |
| `json_decode`：解析 payload + 读 4 个字段 | 1,000,000 | 700.4 ns/op | **154.0 ns/op** | **4.55×** |
| `json_encode`：构造并序列化响应对象 | 1,000,000 | 304.4 ns/op | **237.8 ns/op** | **1.28×** |
| `command_dispatch`：解析 IPC 报文 + 参数解码 + 调用命令 + 序列化响应 | 500,000 | 1080.3 ns/op | **523.7 ns/op** | **2.06×** |

复现：

```powershell
# C++
pwsh -File scripts/build.ps1 -BuildType Release -BuildDir build-rel `
     -ExtraArgs -DTAURI_BUILD_BENCHMARKS=ON
.\build-rel\bench\tauri_bench.exe --out=bench-results/tauri_bench.json

# Rust
cd bench\rust_baseline
cargo run --release
```

设计上为性能做的取舍：

- **yyjson + 零拷贝视图**：解析一次 JSON 文本，`JsonRef` 只在文档内偏移，不做 DOM 拷贝；
  yyjson 原地反转义，字符串直接 `string_view`。
- **无中间的 serde `Value`**：命令参数直接按名字从解析树解码到目标类型。
- **命令表用 `unordered_map<string_view, fn>`**：命令名是编译期字面量，查找零分配。
- **响应用 `JsonWriter` 直接写**：没有“先建 DOM 再序列化”的两遍开销；`RawJson` 可整段透传。
- **事件批量投递**：同一次 `emit` 按窗口聚合 listener id，只发一条 `postMessage`。
- **主线程任务队列**：避免每条 IPC 都 `eval` 字符串（Tauri v1 的响应路径），
  C++→JS 统一走 `PostWebMessageAsJson`。

> 说明：两组基准都是「单机单次」数据，Rust 侧使用 `serde_json::Value` 的常规用法
> （未手写 `Deserialize`），C++ 侧走的是框架真实的注册表分发路径。
> 数字用于说明数量级，不构成跨机器承诺。基准源码与原始 JSON 结果在
> `bench/` 与 `bench/rust_baseline/results.json` 中。

---

## 测试

```powershell
# 单元测试（27 个用例 / 158 条断言，无需 GUI）
pwsh -File scripts/build.ps1 -BuildType Debug -RunTests

# 端到端测试：真实创建 WebView2 窗口，前端调用 8 个命令/事件后退出
.\build\examples\hello\HelloTauri.exe --self-test

# 或注册进 CTest
pwsh -File scripts/build.ps1 -BuildType Debug `
     -ExtraArgs -DTAURI_ENABLE_GUI_TESTS=ON -RunTests
```

| 测试文件 | 覆盖内容 |
| --- | --- |
| `tests/test_json.cpp` | 解析/序列化、转义、数组/对象、`Codec`、`TAURI_JSON_CODEC`、错误路径 |
| `tests/test_core.cpp` | 配置解析、状态管理、事件目标/`once`、命令分发（同步/异步/注入/错误） |
| `tests/test_assets.cpp` | MIME、百分号解码、内存资源表、目录资源、路径穿越防护 |
| `tests/test_path.cpp` | App 目录、系统目录、相对路径解析、非法目录 |
| `examples/hello --self-test` | WebView2 创建、资源协议、IPC、命令、状态、事件、窗口 API 全链路 |

`--self-test` 的输出形如：

```
[self-test] greet -> Hello, Tauri! (from C++17)
[self-test] add_numbers -> 42
[self-test] state counter -> 0 then 1
[self-test] window -> {"label":"main","scaleFactor":1,"title":"Hello, Tauri C++","visible":true}
[self-test] app -> HelloTauri 0.1.0
[self-test] async command -> 81
[self-test] event round trip -> {"from":"webview"}
[self-test] window title -> Hello, Tauri C++ (self-test)
```

---

## 第三方依赖

全部通过 **git submodule** 固定到 release tag（`.gitmodules`）：

| 库 | 版本 | 许可 | 用途 |
| --- | --- | --- | --- |
| [yyjson](https://github.com/ibireme/yyjson) | 0.13.0 | MIT | JSON 解析/序列化（性能核心） |
| [spdlog](https://github.com/gabime/spdlog) | 1.17.0 | MIT | 日志 |
| [asio](https://github.com/chriskohlhoff/asio) | 1.39.0 | BSL-1.0 | 异步线程池、主线程投递 |
| [doctest](https://github.com/doctest/doctest) | 2.5.3 | MIT | 单元测试 |
| [tl::expected](https://github.com/TartanLlama/expected) | 1.3.1 | CC0-1.0 | `tauri::Result<T>`（C++17 无 `std::expected`） |
| [Microsoft.Web.WebView2](https://www.nuget.org/packages/Microsoft.Web.WebView2) | 1.0.3351.48 | Microsoft 许可 | WebView2 SDK（非 git 仓库，由 CMake 从 NuGet 拉取并缓存） |

选型原则：成熟、跨平台、零/低运行时代价；JSON 与日志是热路径，直接选目前最快的 C 实现。

---

## 已知限制

当前实现是「核心框架」而非 Tauri 全家桶，明确未覆盖：

- **仅 Windows**：macOS（WKWebView）/ Linux（WebKitGTK）后端尚未实现，
  但 `runtime/win32` 与 `core` 的边界是为多后端预留的。
- **无菜单栏 / 系统托盘 / 自动更新 / 打包（NSIS、MSI）**。
- **无权限（capabilities）与 IPC 隔离**：Tauri v2 的 ACL 模型没有实现。
- **`TAURI_COMMAND` 的语法是 C++ 版**：`TAURI_COMMAND(name, (type, arg), ...) { ... }`，
  不是逐字照搬 `#[tauri::command]`；返回值类型由 `auto` 推导，不能写 `-> T`。
- **透明窗口**：已设置 WebView2 背景色与分层窗口，但 Windows 上的完全镂空/圆角仍需 DWM 定制。
- **DevTools 关闭**是 no-op（WebView2 未暴露关闭 API），只切回窗口焦点。
- **不兼容官方 `@tauri-apps/api` npm 包**：JS 侧提供的是本项目自带的、接口同名的
  `window.__TAURI__`；线协议见上文，必要时可自行适配。
- **资源内嵌工具**已提供（`tools/asset_embed.cpp`），默认示例走目录加载，
  便于开发期热更新。

## 路线图

1. `tauri_asset_embed` 接入示例（release 构建单文件分发）。
2. 插件体系示例：`fs` / `dialog` / `clipboard` / `shell`。
3. macOS / Linux 后端。
4. 可选的 `@tauri-apps/api` 兼容层。
5. Windows 打包脚本（NSIS）。

---

## 许可证

本项目采用 **MIT OR Apache-2.0** 双许可，与上游 Tauri 保持一致：

- [LICENSE-MIT](LICENSE-MIT)
- [LICENSE-APACHE](LICENSE-APACHE)

API 设计、`tauri.conf.json` 字段与 IPC 命名参考并致敬
[Tauri](https://github.com/tauri-apps/tauri)（MIT OR Apache-2.0）。
本项目为独立实现，未复制 Tauri 的 Rust 源码。

