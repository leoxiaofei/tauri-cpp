# tauri-cpp 代码审核报告

审核时间：2026-12-09
审核范围：`include/tauri`、`src/core`、`src/plugins`、`src/runtime`、`js/` 及构建/测试配置（约 1.7 万行）。
审核方式：逐模块静态审查 + 现有测试基线运行。本地已有的 `build-rel/tests/tauri_tests.exe` 运行结果：27 个用例 / 158 条断言全部通过；源码中实际有 53 个 `TEST_CASE`，当前预编译产物为旧版本，只链接了其中一部分。

## 结论摘要

框架骨架完整，三平台抽象清晰，但存在若干**会在真实使用中触发的内存安全与权限边界问题**。最需要优先处理的是：窗口销毁时的 use-after-free、WebView2 事件回调的悬垂 `this`、IPC 完全没有校验来源/invokeKey、fs scope 可被 `..` 绕过，以及异步命令中注入对象的生命周期错误。

| 严重度 | 数量 | 代表性缺陷 |
| --- | --- | --- |
| 严重 | 3 | 窗口销毁 UAF、WebView2 回调悬垂指针、IPC 无来源校验 |
| 高危 | 4 | fs scope `..` 绕过、权限默认过宽、异步命令悬垂引用、CSP 配置被忽略 |
| 中危 | 6 | 跨线程调用原生 UI、异常跨回调边界、数值窄化 UB、运行时插件脚本不生效、响应原始字节破坏 JSON、label 未转义注入 JS |
| 低危 | 4 | `inner_position()` 返回值错误、错误 JSON 二次解析、更新器文件名可被远端 manifest 污染、头文件缺 `<optional>` |

---

## 一、严重缺陷

### 1. 窗口销毁时 `WebviewCore` 可能在成员函数中被析构（UAF）

**位置**：`src/core/manager.cpp:706-752`，`src/core/manager.cpp:476-483`；调用点见 `src/runtime/win32/runtime.cpp:675-682`、`src/runtime/linux/runtime.cpp:174-177`、`src/runtime/macos/runtime.mm:766-771`。

**问题**：
`WebviewCore::handle_window_event()` 处理 `Destroyed` 事件时调用 `core->unregister_webview(label)`，该函数的 `webviews.erase(...)` 会销毁 `shared_ptr<WebviewCore>`。平台层是用裸指针 `owner_->handle_window_event(event)` 调用的，若 `AppCore::webviews` 是最后一个持有者（例如创建窗口后没有保存 `WebviewWindow` 句柄），`WebviewCore` 会在 `handle_window_event()` 执行中途析构。函数随后仍继续访问 `window_event_handler`、`extra_window_handlers`、`core->window_event_hooks` 等成员，属于典型的 use-after-free。Windows 上还会在 `WM_DESTROY` 处理中重入 `WindowImpl::destroy()`。

**影响**：关闭窗口时崩溃、堆破坏，三平台均受影响。

**建议**：
- 在 `unregister_webview()` 中先把 `shared_ptr` 拷贝到本地变量再 erase，保证调用期间对象存活；
- 平台回调改为通过 `weak_ptr` 加锁后调用，或在 `handle_window_event()` 开头自持 `shared_from_this()`；
- 清理 `WindowImpl::hwnd_`/owner 指针，避免析构时重入 `DestroyWindow`。

### 2. WebView2 事件回调捕获裸 `this`，`close()` 未注销事件

**位置**：`src/runtime/win32/runtime.cpp:696-699, 882-967, 1065-1073`。

**问题**：
`WebViewHost::Impl::attach_handlers()` 中 `add_WebMessageReceived`、`add_NavigationStarting`、`add_NavigationCompleted`、`add_WebResourceRequested`、`add_NewWindowRequested` 的 lambda 全部捕获裸 `this`，间接使用裸 `core_`（`WebviewCore*`）。`close()` 与 `~Impl()` 只调用 `controller_->Close()` 并把 COM 指针置空，没有调用对应的 `remove_*` 取消注册。WebView2 的事件注册/回调对象由 COM 持有，析构后仍可能触发回调，访问已释放的 `Impl` 与 `WebviewCore`。

**影响**：窗口销毁/重建、应用退出阶段随机崩溃；在 IPC 回调中尤其危险。

**建议**：在 `close()` 中按 token 逐一 `remove_*` 并清零 token；回调改为捕获共享状态或 `weak_ptr`，并在入口检查 `core_`/`webview_` 是否仍然有效。

### 3. IPC 没有校验来源，也没有使用生成的 invokeKey

**位置**：`src/core/manager.cpp:574-637`（`handle_ipc_message` 直接解析 `cmd` 并分发）；`src/core/app.cpp:213` 与 `src/core/scripts.cpp:10-22` 生成并注入 `invokeKey`；`js/core.js:56-74` 发送的消息中并无该字段；`src/runtime/win32/runtime.cpp:882-906`、`src/runtime/macos/runtime.mm:143-153`、`src/runtime/linux/runtime.cpp:640-652` 均未检查来源或 frame。

**问题**：
`invokeKey` 被生成并写入 JS 全局对象，但 C++ 侧从不读取、JS 侧也从不发送，实际是“装饰性”字段。任何能向 webview 发消息的页面（包括被允许导航到的外部 URL、WebView2 中的 iframe、WKWebView/WebKitGTK 的任意 frame）都可以构造 `{"cmd":"plugin:fs|write_text_file",...}` 调用本地命令。`plugin:webview|eval`、`plugin:app|exit`、`plugin:shell|open` 都在可调用范围。

**影响**：一旦页面存在 XSS、导航到不可信站点或被嵌入恶意 iframe，即可执行任意 JS、读写文件、启动外部程序。README 已声明无 IPC isolation，但当前代码连最基本的 invokeKey 校验都没做。

**建议**：
1. 前端 IPC 信封携带 `invokeKey`，`handle_ipc_message()` 用常量时间比较后再分发；
2. 三个后端在消息入口检查来源：WebView2 检查 `args->Source`/frame，WK/WebKit 检查 `message.frameInfo.securityOrigin` 或对应 WebKit API；
3. 默认拒绝任意外部导航（`on_navigation` 默认策略改为仅允许资产 origin），需要外部链接时用 `shell.open` 而非在 webview 内导航。

---

## 二、高危缺陷

### 4. fs 权限 scope 可被 `../` 绕过

**位置**：`src/plugins/util.cpp:96-134`，`src/core/path_posix.cpp:212-219`、`src/core/path_win32.cpp:134-141`，`src/core/capabilities.cpp:250-294`。

**问题**：
`resolve_path()` 使用 `std::filesystem::absolute()` 或 `base / relative`，两者都不会消除 `..`；`check_fs_path()` 又能把 `$TEMP/**` 与字面量 `C:/.../Temp/../../secret/x` 匹配成功（glob `**` 可跨 `/`）。因此 capability 中配置了 `$TEMP/**` 时，`$TEMP/../../Windows/...` 仍被视为在 scope 内。deny 规则同样按未规范化字符串匹配，也会被绕过。README 只提示 symlink 需要自行规避，未提示 `..` 这一更基本的绕过。

**影响**：配置了 fs scope 的应用仍可被 frontend 读写 scope 外文件。

**建议**：在 `enforce_path_scope()` 前对路径做 `lexically_normal()`；对已存在路径再用 `weakly_canonical()`（并明确 symlink 策略）；pattern 与 path 都按规范化后的形式比较，deny 优先判断。

### 5. 默认权限过宽，与 Tauri v2 语义不符

**位置**：`src/core/capabilities.cpp:109-137, 374-397`。

**问题**：
- `permission_grants("core:default", id)` 对任意 core 模块命令返回 true，包括 `plugin:webview|eval`、`plugin:app|exit`、`plugin:window|destroy`、`plugin:menu|click`；Tauri 的 `core:default` 只开放一组安全子集。
- 任意 `<plugin>:default` 都直接返回 true；`allows_path()` 遇到无 scope 的 fs 授权即返回 `nullopt`（不限制路径），于是常见写法 `fs:default` 等价于“整个文件系统可读写”。测试 `tests/test_capabilities.cpp:69-94` 也固化了这一行为。

**影响**：开发者按 Tauri 习惯配置 `"core:default"` / `"fs:default"` 时，实际得到远超预期的权限。

**建议**：为 `core:default`、`fs:default`、`shell:default` 等定义明确的权限清单；fs default 使用 Tauri 的内置 scope（如 `$APPDATA/**`）；对 `eval`、`exit`、`shell.open` 要求显式 allow。

### 6. 异步命令中的 `Request`/`State<T>` 存在悬垂引用

**位置**：`include/tauri/command.hpp:277-305`，`include/tauri/ipc.hpp:124-139`，`include/tauri/state.hpp:57-83, 107-119`，`src/core/manager.cpp:611`。

**问题**：
- `handle_ipc_message()` 中的 `Json document` 是局部对象，`Request` 只持有指向它的 `JsonRef`。`TAURI_ASYNC_COMMAND` 把注入的 `Request` 拷贝进 tuple 后投递到线程池；函数返回后 `JsonRef` 即悬垂，worker 读取 `Request::body()` 是 UAF。
- `StateManager::get()` 返回只含裸指针的 `State<T>`，锁释放后 `AppHandle::remove_state<T>()`（`include/tauri/app.hpp:155-157`）或 manager 析构都能让该指针失效。
- 宏文档只提醒“不要用 `std::string_view`”，没有覆盖上述两种更隐蔽的情况。

**影响**：异步命令中偶发崩溃/数据损坏；现有测试 `tests/test_core.cpp:199-220` 名为“async commands”，实际用的是同步 `TAURI_COMMAND`，完全没有覆盖该路径。

**建议**：`Request` 改为拥有 `Json`（shared_ptr 语义）；`State<T>` 改为持有 `shared_ptr<T>`（`get_shared()` 已有基础）；在异步任务存活期间禁止 `remove_state`，或用 weak 指针并在调用点检查。

### 7. `app.security.csp` / `freezePrototype` 等安全配置被静默忽略

**位置**：`src/core/config.cpp:100-105`（仅解析），全库再无使用点。

**问题**：`tauri.conf.json` 中的 `csp`、`freezePrototype`、`dangerousDisableAssetCspModification` 被读入 `Config`，但没有任何代码把它们注入到 HTTP 响应头、`<meta>` 或初始化脚本中。开发者以为配置了 CSP，实际完全没有生效；`withGlobalTauri` 同样未被使用。

**影响**：前端 XSS 防护缺失，且配置给人错误的安全感。

**建议**：至少实现 CSP 注入（native 响应头或文档创建脚本中的 meta），或在配置含这些字段时输出明确警告；`freezePrototype` 在初始化脚本中实现。

---

## 三、中危缺陷

### 8. Window/Webview 接口可从任意线程直接操作原生 UI

**位置**：`src/core/window.cpp:27-140`、`src/core/webview.cpp:89-115`。

**问题**：`Window::set_title/set_size/set_visible` 等直接调用平台 API，没有像 `Webview::eval/navigate` 那样经 `run_on_main_thread()`；GTK/AppKit 的大量 UI 调用并非线程安全。`Webview::set_zoom/set_visible/print/open_devtools` 的 lambda 在进入主线程后直接解引用 `impl_->webview`，而该 `unique_ptr` 可能已被窗口销毁流程置空（虽然 `impl_` 本身由 shared_ptr 保活）。

**影响**：异步命令/后台线程调用窗口 API 时可能崩溃或出现未定义行为。

**建议**：所有 UI 操作统一投递主线程，并在 lambda 内再次检查 `impl_->webview/impl_->window`；将窗口句柄状态读取也改为线程安全或快照式。

### 9. 用户回调异常跨过平台回调边界

**位置**：`src/core/manager.cpp:723`（`window_event_handler` 未 try/catch），`src/core/event.cpp:99-135`（`Listeners::emit` 中 handler 异常会中断后续 listener，`once` 清理也不会执行），`src/core/app.cpp:671-673`（`setup_hook`），`src/core/manager.cpp:890-904`（menu hook 之后的 `emit_event` 在 try 块外）。

**问题**：`WindowEventHandler`/`EventHandler` 是用户提供的 `std::function`。异常从 Win32 `WndProc`、Cocoa delegate、GTK signal 中抛出属于跨 ABI/回调边界的未定义行为；在 `Listeners::emit` 中抛出异常还会导致事件分发不完整。

**建议**：在所有平台回调入口和用户回调调用点统一 `try/catch(std::exception)`，记录日志后继续派发其他 listener。

### 10. 数值窄化缺少范围校验（UB）

**位置**：`include/tauri/json.hpp:320-333`（`Codec` 直接 `static_cast<T>`），`include/tauri/ipc.hpp:637-641`（`json_int_or` 对 real 调 `as_i64()`），`src/core/manager.cpp:77-84, 109-118`（double→int），`src/core/webview_window.cpp:214-220`（double→int）。

**问题**：前端传入 `1e300`、NaN 或超出目标类型范围的整数时，`static_cast<int>` / `static_cast<std::int8_t>` 是未定义行为。IPC 的 `callbackId` 也走这条路径。

**建议**：在 `as_i64/as_u64/as_f64` 与 codec 中做范围检查（可用 `std::isfinite` + 上下界），非法输入返回 `Error::invalid_args`。

### 11. 运行时注册的插件初始化脚本不会注入已有窗口

**位置**：`src/core/app.cpp:351-365`（`AppHandle::plugin`），`src/core/webview_window.cpp:262-269`（只在 build 时遍历 `initialization_scripts`）。

**问题**：`AppHandle::plugin()` 会把脚本追加到 `core_->initialization_scripts`，但已经创建的窗口不会重新注入；只有之后新建的窗口才有该脚本。命令注册是立即生效的，行为不一致，容易让插件 JS API 静默失效。

**建议**：注册时对当前所有窗口调用 `eval(script)`，或明确文档说明仅对新窗口生效。

### 12. `Response::from_raw()` 产出的 body 被当作 JSON 原文拼接

**位置**：`include/tauri/ipc.hpp:85-90`，`src/core/manager.cpp:787-795`。

**问题**：`Response::from_raw()` 设置 `mime = application/octet-stream`，但 `make_response_message()` 无条件把 `response.body` 作为 `data` 的 JSON 字面量拼接。二进制字节不是合法 JSON，`JSON.parse` 在 JS 侧失败，Promise 永远无法 resolve。

**建议**：为二进制响应单独定义线协议（例如 base64 编码后作为字符串，或新增 `type:"rawResponse"` 分支），并保证 `data` 始终是合法 JSON。

### 13. `metadata_script()` 未转义窗口 label

**位置**：`src/core/webview_window.cpp:21-34`。

**问题**：label 被直接拼进 JS 双引号字符串：`i.metadata.currentWindow.label="` + label + `";`。label 来自配置或 `WebviewWindowBuilder::create()` 参数，包含 `"`、`\`、换行时会产生语法错误或注入任意脚本。

**建议**：复用 `JsonWriter::string()` 生成字面量，与 `make_receive_script()` 的做法一致。

### 14. 事件名未校验即注册/发射

**位置**：`src/core/manager.cpp:396-433`。

**问题**：`Listeners::validate_event_name()` 已实现但 JS 侧 `plugin:event|listen/emit` 没有调用，JavaScript 可以注册含特殊字符的事件名。虽然消息体使用 JsonWriter 转义，不会破坏 JSON，但会偏离 Tauri 的事件名约束，并可能导致 C++ 端按名字过滤时的歧义。

**建议**：在 `event_listen/event_unlisten/event_emit/event_emit_to` 入口调用 `validate_event_name()`。

---

## 四、低危 / 一致性问题

1. **`Window::inner_position()` 返回的是 `outer_position()`**：`src/core/window.cpp:64-67`，明显复制粘贴错误。
2. **`InvokeError::from_message()` 会二次解析文本**：`src/core/ipc.cpp:8-19`，异常消息恰好是 `123`/`true`/`{}` 时会被当作 JSON 值返回，前端拿到的 error 不是字符串。建议始终 `writer.string(message)`。
3. **更新器 fallback 文件名未净化**：`src/core/updater.cpp:46-58, 263-265`，`url_file_name()` 对 URL 派生名做了净化，但 URL 名称为空时回退到远端 manifest 的 `info.version`，其中可包含 `../`，导致下载目标路径逃逸。version 也应做同样的字符过滤。
4. **`state.hpp` 缺少 `<optional>`**：`include/tauri/state.hpp:78` 使用 `std::optional`，依赖 `tl/expected.hpp` 的传递包含，换标准库/编译器时可能编译失败。
5. **测试覆盖缺口**：源码 53 个用例，本地预编译二进制只运行了 27 个；“async commands respond from the worker pool” 实际使用同步命令。建议 CI 确认全部用例链接，并补充：异步 Request 注入、窗口销毁 UAF、fs scope `..`、invokeKey 校验的回归测试。

---

## 建议的修复顺序

1. 先修 **#1/#2**（内存安全），否则窗口生命周期相关的任何测试都不稳定；
2. 再修 **#3/#4/#5**（安全边界），这是从“演示框架”走向“可承载真实前端”的关键；
3. 然后修 **#6/#7/#8/#9**，补齐异步与回调的异常/生命周期语义；
4. 最后处理数值、协议一致性与测试覆盖问题，并为上述缺陷补充回归测试。

---

## 修复记录（2026-12-09，已完成）

审核报告中的缺陷均已修复，并完成全目标编译与测试验证。

| 编号 | 修复内容 | 主要文件 |
| --- | --- | --- |
| #1 | `unregister_webview()` 先拷贝 `shared_ptr` 再 `erase()`；`handle_window_event()` 开头 `shared_from_this()` 自持 | `src/core/manager.cpp` |
| #2 | WebView2 `close()` 逐一 `remove_*` 五个事件 token | `src/runtime/win32/runtime.cpp` |
| #3 | JS 发送 `invokeKey`；C++ 常量时间比较；三后端 origin 校验；默认导航仅允许可信 origin；`core.js` 拒绝非 top frame | `js/core.js`、`src/core/manager.cpp`、`src/runtime/{win32,linux,macos}` |
| #4 | fs scope 检查前先 `lexically_normal()`，阻断 `../` 绕过 | `src/plugins/util.cpp`、`src/core/capabilities.cpp` |
| #5 | `core:default` 收窄为安全命令子集；`fs:default` 限定只读 + app data scope | `src/core/capabilities.cpp` |
| #6 | `Request` 拥有 `Json`；`State<T>` 持有 `shared_ptr<T>` | `include/tauri/{ipc,state}.hpp` |
| #7 | CSP meta 注入；`freezePrototype` 初始化脚本 | `src/core/manager.cpp`、`src/runtime/{win32,linux,macos}` |
| #8 | 窗口变更 API 统一主线程调度；webview lambda 内重查 `impl_->webview` | `src/core/{window,webview,webview_window}.cpp` |
| #9 | setup hook、窗口/菜单/托盘事件与监听器全部加异常捕获 | `src/core/{app,manager,event}.cpp` |
| #10 | JSON 数值转换、codec 与窗口尺寸增加范围检查 | `include/tauri/json.hpp`、`src/core/manager.cpp` |
| #11 | 运行时插件脚本注入已有窗口 | `src/core/app.cpp` |
| #12 | 非 JSON `Response::from_raw()` 改为 base64 字符串 | `src/core/manager.cpp` |
| #13 | `metadata_script()` 使用 `JsonWriter` 转义 label | `src/core/webview_window.cpp` |
| #14 | JS 事件命令入口校验事件名 | `src/core/manager.cpp` |
| 低危 1-5 | `inner_position()` 平台实现；错误消息始终字符串化；更新器 fallback 文件名净化；补充 `<optional>`；补齐测试 | 见对应源码与 `tests/` |

修复过程中另外发现并修正了两处问题：Windows/macOS 后端把 `AppCore::config` 成员误写为 `config()` 并多调用了一层不存在的 `core()`；异步测试错误地用同步命令名 `add_numbers` 调用 `async_add`。同时清理了全部 `[[nodiscard]]` 与未使用参数编译警告。

**验证结果**：MSVC 14.51.36231 + Windows SDK 10.0.26100.0 下全目标构建成功、无编译警告；测试套件 **59 个用例 / 352 条断言全部通过**。新增回归覆盖：真正异步命令、数值范围检查、纯文本错误消息、fs scope `../`、默认权限约束、IPC origin 白名单、CSP 注入。

**剩余说明**：窗口销毁 UAF 与恶意 iframe 的完整端到端回归依赖桌面 GUI 会话（选项 `TAURI_ENABLE_GUI_TESTS=ON`），当前未纳入默认测试；纯逻辑层（origin 判定、CSP、路径与权限）已覆盖。
