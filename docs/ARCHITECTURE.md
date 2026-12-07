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
│ 平台运行时 src/runtime/win32/runtime.cpp                    │
│   EventLoop (消息泵 + 主线程任务队列)                        │
│   WindowImpl (Win32 窗口、DPI、主题)                         │
│   WebViewHost (WebView2 controller、资源拦截、IPC)           │
├────────────────────────────────────────────────────────────┤
│ 第三方      yyjson / spdlog / asio / tl::expected / WebView2 │
└────────────────────────────────────────────────────────────┘
```

依赖方向严格单向：`include` 不依赖 `src`，`core` 只通过 `runtime.hpp` 中声明的少量
平台接口与 Win32 交互。未来接 macOS/Linux 时，新增 `src/runtime/<platform>/` 并让
`AppCore` 选择实现即可。

---

## 2. 线程模型

| 线程 | 职责 |
| --- | --- |
| **主线程（UI 线程）** | 创建窗口与 WebView2、派发 IPC 命令（同步命令）、执行 `ExecuteScript`、投递事件与响应 |
| **asio 线程池** | `TAURI_ASYNC_COMMAND` 的命令体、`async_runtime::spawn` 的任务 |
| **WebView2 渲染/浏览器进程** | 页面渲染、JS 执行；通过 `postMessage` 与宿主通信 |

关键约束与做法：

1. **WebView2 不允许在其事件回调中重入**（如在 `WebMessageReceived` 里同步
   `ExecuteScript`）。因此所有需要在主线程执行的动作——包括命令响应、`eval`、
   `emit` 投递——都进入 `EventLoop::post` 的延迟队列，由 `WM_APP` 消息在下一轮
   消息泵中执行。
2. 异步命令先在主线程**解码参数**（`State<T>` 等注入参数与平台对象绑定），再在线程池
   执行命令体，最后把响应通过 `async_runtime::run_on_main_thread` 投回主线程。
   因此异步命令的参数必须是可拷贝的，文档建议用 `std::string` 而非 `std::string_view`。
3. `StateManager` 使用 `std::shared_mutex`；`Listeners`、窗口表同样加锁，
   跨线程读取安全。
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

- **JS → C++**：`window.chrome.webview.postMessage(JSON.stringify(envelope))`。
  WebView2 以字符串形式交给宿主，`TryGetWebMessageAsString` 取回后交给
  `AppCore::handle_ipc_message`。
- **C++ → JS**：`ICoreWebView2::PostWebMessageAsJson(json)`。页面在 `core.js`
  中注册 `message` 监听器，按 `type` 分发到回调或事件监听器。

不采用 `ExecuteScript("__TAURI_INTERNALS__.runCallback(...)")` 的原因：
`PostWebMessageAsJson` 不需要编译 JS，串行化路径更短，且避免了字符串拼接与转义。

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

`https://tauri.localhost/<path>` 的请求由 WebView2 的 `WebResourceRequested`
事件拦截：

1. `AddWebResourceRequestedFilter` 注册 `https://tauri.localhost/*`、
   `http://tauri.localhost/*` 以及每个自定义协议 `https://<scheme>.localhost/*`；
2. 解析 URI → 百分号解码 → 去掉查询串 → 归一化路径；
3. 命中 `tauri.localhost` 时查 `AssetResolver`（内存表或目录）；
4. 其它 host 去掉 `.localhost` 后查 `Builder::register_uri_scheme_protocol` 注册的表；
5. 用 `SHCreateMemStream` + `CreateWebResourceResponse` 构造响应，附
   `Content-Type`、`Access-Control-Allow-Origin: *`、`Cache-Control: no-cache`；
6. 找不到返回 404，自定义协议抛异常返回 500。

`AssetResolver` 拒绝包含 `..` 的路径，目录模式只读普通文件。

### 内嵌资源

`tools/asset_embed.cpp` + `cmake/EmbedAssets.cmake` 在构建期扫描前端目录，
生成 `std::unordered_map<std::string, std::string>`（键为 `/` 分隔的相对路径）。
示例默认开启内嵌，`HelloTauri.exe` 可以脱离工作目录从 `%TEMP%` 启动并正常加载页面。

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

基准结果与复现方式见 README 的[性能](../README.md#性能)一节。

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
