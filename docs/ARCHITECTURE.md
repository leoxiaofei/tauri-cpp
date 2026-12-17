# 架构说明

本文记录 `tauri-cpp` 的内部分层、线程模型、生命周期与协议约定，作为 README 的补充。
阅读顺序建议：先看 `include/tauri/tauri.hpp` 的公共 API，再看 `src/core/internal.hpp`
的内部结构，最后看 `src/runtime/win32/runtime.cpp` 的平台实现。

---

## 1. 分层

```
┌────────────────────────────────────────────────────────────┐
│ 应用代码 (examples/hello/src/main.cpp)                      │
├────────────────────────────────────────────────────────────┤
│ 公共 API   include/tauri/*.hpp                              │
│   Builder / App / AppHandle / WebviewWindow / Window        │
│   TAURI_COMMAND / generate_handler / EmitArgs / State       │
├────────────────────────────────────────────────────────────┤
│ 核心实现   src/core/*.cpp                                   │
│   json  config  event  ipc  command  manager  app           │
│   assets  path  async  window  webview  webview_window      │
├────────────────────────────────────────────────────────────┤
│ 平台运行时 src/runtime/<platform>/                          │
│   win32/   EventLoop (消息泵) + WindowImpl (HWND) +         │
│            WebViewHost (WebView2)                          │
│   macos/   EventLoop (NSApp) + WindowImpl (NSWindow) +      │
│            WebViewHost (WKWebView, Objective-C++)           │
│   linux/   EventLoop (gtk_main) + WindowImpl (GtkWindow) +  │
│            WebViewHost (WebKitGTK)                         │
├────────────────────────────────────────────────────────────┤
│ 第三方      yyjson / spdlog / asio / tl::expected /         │
│             WebView2 (Win) / Cocoa+WebKit (mac) /           │
│             GTK3+WebKitGTK (Linux)                          │
└────────────────────────────────────────────────────────────┘
```

依赖方向严格单向：`include` 不依赖 `src`，`core` 只通过
`src/runtime/<platform>/runtime.hpp` 中声明的少量平台接口与原生 API 交互。
三个后端共享 `src/runtime/runtime_common.hpp`（窗口/WebView 选项、可执行文件路径、
重启进程、资源协议 origin），核心层代码不包含任何平台头文件。

---

## 2. 线程模型

| 线程 | 职责 |
| --- | --- |
| **主线程（UI 线程）** | 创建窗口与 WebView、派发 IPC 命令（同步命令）、执行脚本、投递事件与响应 |
| **asio 线程池** | `TAURI_ASYNC_COMMAND` 的命令体、`async_runtime::spawn` 的任务 |
| **WebView 渲染/浏览器进程** | 页面渲染、JS 执行；通过平台消息通道与宿主通信 |

三个平台的主线程任务队列：

| 平台 | 事件循环 | 延迟任务 | 退出 |
| --- | --- | --- | --- |
| Windows | `GetMessage`/`DispatchMessage` | `PostMessage(WM_APP)` 到消息窗口 | `PostQuitMessage` |
| macOS | `[NSApp run]` | `dispatch_async(dispatch_get_main_queue())` | `[NSApp stop:]` + 唤醒事件 |
| Linux | `gtk_main()` | `g_idle_add` | `gtk_main_quit()` |

关键约束与做法：

1. **WebView 不允许在其事件回调中重入**（如在 `WebMessageReceived` /
   `didReceiveScriptMessage` 里同步执行脚本）。因此所有需要在主线程执行的动作——
   包括命令响应、`eval`、`emit` 投递——都进入事件循环的延迟队列，在下一轮循环执行。
2. 异步命令先在主线程**解码参数**（`State<T>` 等注入参数与平台对象绑定），再在线程池
   执行命令体，最后把响应通过 `async_runtime::run_on_main_thread` 投回主线程。
   因此异步命令的参数必须是可拷贝的，文档建议用 `std::string` 而非 `std::string_view`。
3. `StateManager` 使用 `std::shared_mutex`；`Listeners`、窗口表同样加锁，跨线程读取安全。
4. 事件回调在**触发线程**上执行：主线程 `emit` 就同步回调 C++ 监听器；线程池里
   `emit` 则在线程池线程回调。需要操作 UI 时使用 `app.run_on_main_thread(...)`。

---

## 3. 生命周期

```
Context ──config/assets──► Builder ──build()──► AppCore (shared_ptr)
                                                  │
                    ┌─────────────────────────────┼───────────────────────────┐
                    ▼                             ▼                           ▼
             CommandRegistry               StateManager                 windows map
                    │                             │                     label → WebviewCore
                    └──────────────► WebviewCore ◄┘                           │
                                        │                                    │
                        ┌───────────────┴───────────────┐                    │
                        ▼                               ▼                    │
                   WindowImpl                      WebViewHost ◄─────────────┘
                   （HWND，非拥有）                 （controller/webview）
```

- `AppHandle` / `Window` / `Webview` / `WebviewWindow` 都是**廉价可拷贝句柄**，
  内部 `shared_ptr<AppCore>` 或 `shared_ptr<WebviewCore>`。
- `WebviewCore` 拥有 `WindowImpl` 与 `WebViewHost`；`WindowImpl` 只持有
  `WebViewHost*` 的非拥有指针，避免循环销毁。
- 窗口 `WM_DESTROY` → `WebviewCore::handle_window_event(Destroyed)`：
  1. 标记 `alive=false`；
  2. 关闭并释放 WebView2 controller；
  3. 从 `AppCore::webviews` 与 JS 监听器表中移除；
  4. 若这是最后一个窗口且事件循环在运行，请求退出。

---

## 4. IPC 协议

### 4.1 传输

- **JS → C++**：`postMessage(JSON.stringify(envelope))`，每个平台由 `core.js` 自动选择通道：
  - WebView2：`window.chrome.webview.postMessage` → `WebMessageReceived`；
  - WKWebView：`window.webkit.messageHandlers.tauri.postMessage` → `WKScriptMessageHandler`；
  - WebKitGTK：同名通道 → `script-message-received::tauri`。
  宿主收到 JSON 后交给 `AppCore::handle_ipc_message`。
- **C++ → JS**：
  - Windows：`ICoreWebView2::PostWebMessageAsJson`，页面监听 `message` 事件；
  - macOS/Linux：执行 `window.__TAURI_INTERNALS__.receiveJson(<字符串字面量>)`，
    由 `core.js` 解析并分发。

Windows 不走 `eval` 的原因：`PostWebMessageAsJson` 不需要编译 JS，串行化路径更短；
macOS/Linux 的 WebView 没有等价的“宿主直接投递 JSON”API，因此采用与 Tauri 相同的
`eval` 回退路径，但只传一条紧凑的 JSON 字符串，没有字符串拼接与转义开销。

### 4.2 报文

```jsonc
// JS → C++
{ "cmd": "greet",
  "callbackId": 17,         // 成功回调 id（JS 侧 Map 索引）
  "errorId": 18,            // 失败回调 id
  "payload": { "name": "Tauri" } }

// C++ → JS
{ "type": "response", "id": 17, "ok": true,  "data": { … } }
{ "type": "response", "id": 18, "ok": false, "data": "error message" }

// C++ → JS（事件，一次 emit 每个窗口一条）
{ "type": "event", "event": "backend-ping", "payload": {…}, "ids": [3, 9] }
```

### 4.3 命令分发

`CommandRegistry` 是 `unordered_map<string_view, CommandInvoker>`：

```cpp
using CommandInvoker = void (*)(CommandContext&, const JsonRef&, const ResponseSender&);
```

`TAURI_COMMAND` 会生成一个结构体（命令名 + `invoke_erased<>` 模板），
`generate_handler<...>()` 把它们的函数指针注册进注册表。模板延迟实例化
（`template <typename __TauriDummy>` + 显式模板实参）是为了让命令体在
`generate_handler` 使用点可见——C++ 无法像 Rust 宏那样跨 token 注入函数体。

参数解码顺序：

1. `State<T>` / `AppHandle` / `WebviewWindow` / `Request` → 从 `CommandContext` 注入；
2. 其它类型 → `payload.get("参数名")` + `Codec<T>::from_json`；
3. 字段缺失报 `missing field`，类型不符报 `expected X, found Y`；
4. 任何 `tauri::Error` / `std::exception` 都会被包装层捕获并转成错误响应。

---

## 5. 资源协议

三个平台都把应用资源映射到一个自定义 origin：

| 平台 | origin | 实现 |
| --- | --- | --- |
| Windows | `https://tauri.localhost/` | `WebResourceRequested` + `AddWebResourceRequestedFilter` |
| macOS | `tauri://localhost/` | `WKURLSchemeHandler` |
| Linux | `tauri://localhost/` | `webkit_web_context_register_uri_scheme` |

解析流程一致：

1. 解析 URI → 百分号解码 → 去掉查询串 → 归一化路径（`/` → `/index.html`）；
2. 命中 `tauri` origin 时查 `AssetResolver`（内存表或目录）；
3. 其它 scheme 查 `Builder::register_uri_scheme_protocol` 注册的表；
4. 构造响应：Content-Type 由扩展名推断，附 `Access-Control-Allow-Origin: *`；
5. 找不到返回 404，自定义协议抛异常返回 500。

平台差异：

- Windows 的 `WebResourceRequested` 只能看到请求头，因此 IPC 不走自定义协议；
- macOS 的 `WKURLSchemeHandler` 也是纯请求驱动，响应通过 `NSHTTPURLResponse` 返回；
- Linux 的 `WebKitURISchemeRequest` 用 `webkit_uri_scheme_response_set_status` 设置状态码。

`AssetResolver` 拒绝包含 `..` 的路径，目录模式只读普通文件。

### 内嵌资源

`tools/asset_embed.cpp` + `cmake/EmbedAssets.cmake` 在构建期扫描前端目录，
生成 `std::unordered_map<std::string, std::string>`（键为 `/` 分隔的相对路径）。
字节以 16 进制转义的字符串字面量输出，每段最多 4096 字节（低于 MSVC 单个字面量 16 KB 的上限）；
CMake 模块按 `INPUT` 下的每个文件声明依赖，改了任何一个文件都会重新生成。
示例默认开启内嵌，`HelloTauri` 可以脱离工作目录启动并正常加载页面
（三个平台均已用 `--self-test` 验证）。

---

## 6. 事件系统

两层实现：

- **C++ 监听器**：`Listeners`（`shared_mutex` + `event → [ids]` 索引）。`emit` 时在锁内
  拷贝匹配的 handler 列表，锁外依次回调，避免回调中注册/注销导致死锁；`once`
  监听器在回调完成后统一移除。
- **JS 监听器**：`plugin:event|listen` 把 `{label, event, target, handlerId}` 存进
  `AppCore::js_listeners`。`emit` 时按窗口聚合命中 id，每个窗口只发一条
  `{"type":"event"}` 报文；页面再按 id 调用本地回调。

目标匹配规则（`EventTarget::matches`）：

| emitter | listener | 是否命中 |
| --- | --- | --- |
| `Any` | 任意 | ✅ |
| 任意 | `Any` | ✅ |
| `AnyLabel{label}` | 任意带同名 label | ✅ |
| 具体 kind | 同名 kind + label | ✅ |

`Window::emit` 使用 `AnyLabel{label}`，因此 `window.listen`、`app.listen`、
`emit_to(EventTarget::window("main"))` 可以互相命中。

---

## 7. 错误处理

- 公共 API 使用 `tauri::Result<T>`（`tl::expected`），与 Rust 的 `Result` 形状一致；
- 命令体可以直接 `throw tauri::Error`，包装层统一转成 `{"ok":false}`；
- `Json` 解析错误包含字节位置；`decode_arg` 错误包含字段名；
- 平台失败（窗口创建、WebView2 缺失）返回 `Error::window` / `Error::webview`，
  并在日志中给出 HRESULT。

### 日志

`src/core/log.cpp` 里的 `init_logger()` 默认建一个只写控制台的 `tauri` logger 并设为 spdlog 的默认
logger。进程启动时它记住 spdlog 原本的默认 logger：调用时默认 logger 已经不是那一个，说明宿主程序
自己配置过日志（例如同时写文件），这时不替换、也不改级别，`logger()` 始终返回宿主当前的默认 logger。
作为子工程接入时宿主多半有自己的日志体系，靠这一条保证 tauri-cpp 的日志和宿主的进同一个文件。

---

## 8. 性能要点

| 决策 | 收益 |
| --- | --- |
| yyjson + `JsonRef` 零拷贝视图 | 解析后不再构造 DOM，字符串原地反转义 |
| `JsonWriter` 直接序列化 | 响应路径无中间 `Json` 对象 |
| `unordered_map<string_view, fn>` | 命令查找零分配 |
| 事件按窗口聚合 | N 个监听器 → 1 条 `postMessage` |
| 主线程任务队列 | 避免在 WebView2 回调中重入（正确性 + 稳定性） |
| `TAURI_ASYNC_COMMAND` 线程池 | 慢命令不阻塞 UI 线程 |

基准结果与复现方式见 README 的[性能](../README.zh-CN.md#性能)一节。

---

## 9. 扩展点

1. **自定义协议**：`Builder::register_uri_scheme_protocol`。
2. **插件**：继承 `tauri::Plugin`，实现 `name()`、`commands()`、
   `initialization_script()`、`initialize()`；命令名会自动加
   `plugin:<name>|` 前缀。
3. **JSON 类型**：`TAURI_JSON_CODEC(Type, (json_key, member), ...)` 或手写
   `tauri::Codec<T>` 特化。
4. **新平台**：实现 `EventLoop` / `WindowImpl` / `WebViewHost` 的等价物，
   核心层无需改动。

---

## 10. 平台后端

三个后端实现同一组内部接口（`src/runtime/<platform>/runtime.hpp`，公共签名一致），
核心层通过 `#include "runtime.hpp"` 由 CMake 的 include 路径选择具体实现。

| 能力 | Windows (`runtime/win32`) | macOS (`runtime/macos`) | Linux (`runtime/linux`) |
| --- | --- | --- | --- |
| 事件循环 | `GetMessage` 泵 + 隐藏消息窗口 | `[NSApp run]` + main queue | `gtk_main` + `g_idle_add` |
| 窗口 | `HWND`，DPI 感知 v2，DWM 深色标题栏 | `NSWindow`，`backingScaleFactor`，`NSAppearance` | `GtkWindow`，GTK scale factor，`GtkSettings` |
| 事件 | `WndProc`（`WM_SIZE`/`WM_MOVE`/`WM_DPICHANGED`/`WM_CLOSE`/`WM_DESTROY`） | `NSWindowDelegate` | GTK 信号（`configure-event`/`delete-event`/`destroy`/`focus-*`） |
| WebView | WebView2 controller（共享浏览器环境） | `WKWebView` + `WKUserContentController` | `WebKitWebView` + `WebKitUserContentManager` |
| JS 初始化脚本 | `AddScriptToExecuteOnDocumentCreated` | `WKUserScript`（AtDocumentStart） | `WebKitUserScript`（AtDocumentStart） |
| 资源协议 | `WebResourceRequested`（`https://tauri.localhost`） | `WKURLSchemeHandler`（`tauri`） | URI scheme（`tauri`） |
| 缩放 | `put_ZoomFactor` | `pageZoom` | `webkit_web_view_set_zoom_level` |
| DevTools | `OpenDevToolsWindow` | `inspectable`（macOS 13.3+） | `WebKitWebInspector` |
| 可执行路径 | `GetModuleFileNameW` | `_NSGetExecutablePath` | `/proc/self/exe` |
| 重启进程 | `CreateProcessW` | `posix_spawn` | `posix_spawn` |

新增平台只需：

1. 在 `src/runtime/<platform>/` 实现 `runtime.hpp` 的 `EventLoop`、`WindowImpl`、
   `WebViewHost`（签名可参考另外两个后端）；
2. 在 `runtime_common.hpp` 之外补充该平台的 `executable_path`、`restart_process`、
   `default_asset_origin`；
3. 在根 `CMakeLists.txt` / `src/CMakeLists.txt` 里加入平台分支与链接项；
4. 实现 `src/core/path_<platform>.cpp`（参考 `path_win32.cpp` / `path_posix.cpp`）；
5. 在 `js/core.js` 中补充该 WebView 引擎的传输通道（当前支持 WebView2 与 WebKit 两类）。

`assets.hpp` 的 `kDefaultAssetOrigin`、`path::PathResolver`、`AppHandle::restart`
等公共行为已按平台抽象，应用代码无需 `#ifdef`。

---

## 11. 内置插件与原生 UI

### 11.1 插件

`tauri::Plugin` 的实现位于 `src/plugins/`，通过 `Builder::plugin()` 注册。
命令注册使用公共辅助 `tauri::register_command<Fn>(registry, "name")`，
`Builder::build()` 统一加 `plugin:<name>|` 前缀（命令名已含 `|` 时原样保留）。

| 插件 | 命令（`plugin:<name>|` 之后） | 实现 |
| --- | --- | --- |
| `fs` | `read_text_file`、`write_text_file`、`read_binary_file`、`write_binary_file`、`exists`、`mkdir`、`remove`、`read_dir`、`rename`、`copy`、`metadata`、`canonicalize` | `std::filesystem`，路径经 UTF-8 与平台路径互转 |
| `dialog` | `open`、`save`、`message` | 平台原生对话框（IFileOpenDialog/NSOpenPanel/GtkFileChooserDialog） |
| `clipboard` | `read_text`、`write_text`、`has_text` | Win32 Clipboard / NSPasteboard / GtkClipboard |
| `shell` | `open` | ShellExecuteEx / NSWorkspace / gtk_show_uri_on_window |

路径参数支持 `baseDir`（`AppConfig`、`AppData`、`Temp`、`Resource`、`Home` 等），
由 `path::PathResolver` 解析；未提供时按普通路径处理（相对路径基于当前工作目录）。
当前没有 Tauri v2 的 capability/scope 限制，文件系统访问范围由应用自行约束。

### 11.2 菜单栏、托盘与全局快捷键

`runtime_common.hpp` 声明了一组 UI 接口，三个后端各自实现：

```text
set_app_menu(Menu, callback) / remove_app_menu() / set_app_menu_visible(bool)
create_tray(TrayCreateOptions, menu_callback, click_callback) / remove_tray / set_tray_* / tray_is_visible
register_global_shortcut(accelerator, handler) / unregister_global_shortcut / unregister_all_global_shortcuts
```

| 能力 | Windows (`ui.cpp`) | macOS (`runtime.mm`) | Linux (`ui.cpp`) |
| --- | --- | --- | --- |
| 应用菜单栏 | 每窗口 `SetMenu` + `WM_COMMAND` | `NSApp.mainMenu` + `NSMenuItem` target/action | `GtkMenuBar` 插入窗口 GtkBox |
| 窗口级菜单 | 每窗口 `HMENU` 覆盖应用菜单 | 返回 `Error::unsupported` | 每窗口 `GtkMenuBar` 覆盖应用菜单 |
| 菜单 accelerator | `CreateAcceleratorTable` + 消息循环 `TranslateAccelerator` | `keyEquivalent` + modifier mask | 菜单标签展示（未注册 GTK accel） |
| 菜单事件 | 命令 id → `MenuId` 映射 | `representedObject` 存 id | `g_signal_connect_data` 携带 id |
| 托盘 | `Shell_NotifyIcon` + 隐藏消息窗口 | `NSStatusItem` + `NSMenu` | AppIndicator（`libayatana-appindicator3`），无则回退 `GtkStatusIcon` |
| 托盘菜单 | `TrackPopupMenu(TPM_RETURNCMD)` | `statusItem.menu` | `gtk_menu_popup_at_pointer` |
| 全局快捷键 | `RegisterHotKey` + `WM_HOTKEY` | Carbon `RegisterEventHotKey` | X11 `XGrabKey` + GDK 事件过滤器；Wayland 使用 xdg-desktop-portal `GlobalShortcuts`（GDBus） |

菜单点击统一进入 `AppCore::handle_menu_click`：先执行内置动作
（`quit`/`close`/`minimize`/`undo`/`redo`/`cut`/`copy`/`paste`/`select_all`），
再调用用户的 `on_menu_event`，最后向 JS 广播 `menu` 事件
（`{"id": ..., "source": "menu", "window": "<label>"}`；应用级菜单没有 `window` 字段）。
托盘点击广播 `tray` 事件。

窗口级菜单通过 `Window::set_menu` / `Window::remove_menu` 安装，命令行等价物是
`plugin:menu|set_window_menu`（`{label, items}`）与 `|remove_window_menu`，
JS 侧为 `win.setMenu(items)` / `win.removeMenu()` / `win.hasMenu()`。菜单项 JSON
格式见 `menu_from_json`（`id`/`text`/`accelerator`/`enabled`/`checked`/`separator`/`items`）。

`plugin:menu|click` 命令直接调用同一条路径（可选 `label` 参数用于窗口级事件），
便于前端或自动化测试触发菜单动作。

Linux 的 X11 快捷键在 `ui.cpp` 中通过 `XGrabKey` 抓取（同时处理 NumLock/CapsLock
组合），再用 `gdk_window_add_filter` 拦截 `KeyPress` 分发。Wayland 会话改用
xdg-desktop-portal 的 `org.freedesktop.portal.GlobalShortcuts`（GDBus）：启动时
`CreateSession`，注册时 `BindShortcuts` + `Response` 信号，收到 `Activated` 后按
shortcut id 回调；portal 不可用时注册返回 `Error::unsupported`。AppIndicator
通过 pkg-config `ayatana-appindicator3-0.1` 可选启用（`TAURI_HAS_APPINDICATOR`）。

---

## 12. 更新器

实现位于 `include/tauri/updater.hpp`、`src/core/updater.cpp` 与
`src/plugins/updater.cpp`，平台相关部分在 `runtime_common.hpp` 中声明。

### 12.1 检查流程

1. 读取 `plugins.updater`（`Config::plugins()`），得到 `endpoints`、`pubkey`、
   `target`（缺省由编译期平台决定：`windows-x86_64`、`darwin-aarch64`、
   `linux-x86_64` …）和当前版本（`tauri.conf.json` 的 `version`）。
2. endpoint 支持 `{{target}}`、`{{arch}}`、`{{os}}`、`{{current_version}}` 占位符。
3. 依次 `GET` 每个 endpoint，解析 `latest.json`：
   ```json
   { "version": "0.2.0", "notes": "...", "pub_date": "...",
     "platforms": { "<target>": { "signature": "...", "url": "..." } } }
   ```
   也接受顶层 `url`/`signature`（无 `platforms` 时）。
4. `compare_versions` 按数字段比较，缺省段补 0；`-prerelease` 低于正式版本。
5. 至少一个 endpoint 正常响应但没有更新 → 返回 `nullopt`；全部失败 → 返回错误。

### 12.2 下载与校验

- 下载到临时目录 `tauri-cpp-updater/`，保留 URL 中的文件名（非法字符替换为 `_`）。
- 读取文件后调用 `verify_minisign(data, signature, pubkey)`：
  - 解析 42 字节公钥（`Ed` + 8 字节 key id + 32 字节公钥）；
  - 解析签名结构（2 字节算法 + 8 字节 key id + 64 字节签名），校验 key id；
  - `ED`：对 BLAKE2b-512(file) 做 Ed25519 验签；`Ed`：对文件原文验签
    （与 minisign 2.x 的常量命名一致，注意与旧文档相反）；
  - 若存在 trusted comment 的全局签名，则对 `signature || comment` 验签
    （兼容带/不带 `trusted comment: ` 前缀两种编码）。
- 校验失败会删除下载文件并返回错误；成功后返回本地路径。

### 12.3 安装

`install_update_package()` 是“尽力而为”的平台启动器：

| 平台 | 行为 |
| --- | --- |
| Windows | `ShellExecuteW(L"open", package)`，交给 NSIS/MSI 安装器（UAC 由系统处理） |
| macOS | `[[NSWorkspace sharedWorkspace] openURL:fileURL]`，交给 `.pkg`/`.dmg` 安装器 |
| Linux | `chmod +x` 后 `xdg-open` |

因此更新器负责“检查 + 下载 + 验签 + 启动安装器”，不实现 Tauri 的静默
NSIS/`.app` 替换流程（打包管线仍在路线图中）。

### 12.4 HTTP 抽象

`runtime_common.hpp` 声明 `platform_http_get` / `platform_http_download`，
`src/core/http.cpp` 统一处理 `file://`（供测试与离线场景）后转发：

| 平台 | 实现 | 依赖 |
| --- | --- | --- |
| Windows | WinHTTP | 系统库 `winhttp` |
| macOS | NSURLSession + dispatch semaphore | 系统框架 |
| Linux | libcurl | `libcurl4-openssl-dev` |

### 12.5 安全说明

- 无签名或签名校验失败一律拒绝安装；公钥只来自应用配置，不来自服务端。
- 不做自动降级；仅当远端版本高于当前版本才返回更新。
- 没有 Tauri v2 的 capability/ACL 限制，更新 endpoint 与公钥由应用自行钉死。


---

## 13. 打包

打包由 CPack 驱动，配置集中在 `cmake/TauriPackaging.cmake`，安装规则写在
`examples/hello/CMakeLists.txt`（应用自己的 target 可照此添加 `install()`）。

| 平台 | 生成器 | 产物 | 关键变量 |
| --- | --- | --- | --- |
| Windows | `NSIS;ZIP`（无 makensis 时退化为 ZIP） | `HelloTauri-<ver>-win64.exe`、`.zip` | `CPACK_NSIS_*`、`CPACK_NSIS_MUI_ICON` |
| macOS | `DragNDrop;TGZ` | `.dmg`（内含 `HelloTauri.app`）、`.tar.gz` | `CPACK_DMG_VOLUME_NAME` |
| Linux | `DEB;TGZ` | `hellotauri_<ver>_amd64.deb`、`.tar.gz` | `CPACK_DEBIAN_PACKAGE_*` |

- macOS 的 `.app` 不是 CPack Bundle 生成器产出的，而是通过 install 规则直接组装
  `HelloTauri.app/Contents/{MacOS,Resources,Info.plist}`，这样可精确控制
  `CFBundleExecutable`/`CFBundleIconFile`；DragNDrop 再把整棵树封装成 DMG。
- Linux 包名（`CPACK_DEBIAN_PACKAGE_NAME`）使用小写 `hellotauri`（Debian 政策），
  显示名仍是 `HelloTauri`；`.desktop` 与 SVG 图标分别安装到
  `share/applications`、`share/icons/hicolor/scalable/apps`。
- Windows NSIS 安装包包含开始菜单快捷方式与卸载器；更新器调用 `.exe` 时追加
  `/S`、调用 `.msi` 时走 `msiexec /qn`，实现静默安装（仍由系统弹 UAC）。
- CPack 产物统一输出到 `<build>/packages`，CI 的 Release 任务上传为三个 artifact。

没有实现：代码签名/公证、Linux AppImage。


---

## 14. Capabilities / ACL

实现位于 `include/tauri/capabilities.hpp`、`src/core/capabilities.cpp`，
配置解析在 `src/core/config.cpp`，运行时检查在 `AppCore`（`manager.cpp`）。

### 14.1 配置

`app.security.capabilities` 可以混合内联对象和 identifier 字符串；capability 文件
放在 `<config dir>/capabilities/*.json`。未在配置里显式列出 identifier 时自动启用
目录下所有文件，显式列出时只启用列出的（内联对象始终生效）。

```json
{
  "identifier": "main-window",
  "windows": ["main"],
  "permissions": [
    "core:event:default",
    {"identifier": "fs:allow-read-text-file",
     "allow": [{"path": "$TEMP/**"}],
     "deny": [{"path": "$TEMP/secret/**"}]}
  ]
}
```

### 14.2 运行时

- `Builder::build()` 解析配置后构造 `CapabilitySet`（没有 capability 时不启用 ACL，
  保持向后兼容）。
- `AppCore::handle_ipc_message` 在调用 `CommandRegistry::invoke` 前检查
  `capabilities.allows(command, window_label)`；拒绝时返回错误并记录 warn 日志。
- 应用自定义命令（没有 `plugin:` 前缀）默认允许，这一点与 Tauri v2 一致。
- 权限名会做 kebab-case ↔ snake_case 归一化（`allow-read-text-file` 对应
  `read_text_file`）。
- `CommandContext` 携带 `window_label` 和 `path_allowed` 回调；fs 插件的
  `resolve_path` 在解析后调用该回调，越界路径抛 `Error::permission`。
- fs scope 的路径变量由 `path::PathResolver` 展开（`$APPDATA`、`$TEMP`、`$HOME`、
  `$RESOURCE` 等）；`*` 不跨目录、`**` 跨目录、`deny` 优先。

### 14.3 与 Tauri 的差距

- 没有 `platforms` / `remote.urls` 过滤、没有 IPC isolation pattern。
- 没有应用命令的权限声明（Tauri 通过 build manifest 支持）。
- fs scope 是词法匹配；symlink 可绕过，需要应用规避。

