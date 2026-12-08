// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Minimal Tauri-C++ application showing commands, async commands, state,
// events and window APIs.

#include <tauri/tauri.hpp>

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <unordered_map>

#if defined(TAURI_HELLO_EMBEDDED_ASSETS)
extern const std::unordered_map<std::string, std::string>* tauri_embedded_assets();
extern const std::string* tauri_embedded_config();
#endif

namespace {

struct Counter {
  int value = 0;
};

std::atomic<int> g_self_test_reports{0};
bool g_self_test = false;

}  // namespace

TAURI_COMMAND(greet, (std::string, name)) {
  return std::string("Hello, ") + name + "! (from C++17)";
}

TAURI_ASYNC_COMMAND(add_numbers, (int, a), (int, b)) { return a + b; }

TAURI_COMMAND(bump_counter, (tauri::State<Counter>, counter)) {
  counter->value += 1;
  return counter->value;
}

TAURI_COMMAND(counter_value, (tauri::State<Counter>, counter)) { return counter->value; }

TAURI_COMMAND(window_info, (tauri::WebviewWindow, window)) {
  tauri::JsonWriter writer;
  writer.begin_object();
  writer.key("label").string(window.label());
  writer.key("title").string(window.title());
  writer.key("scaleFactor").real(window.scale_factor());
  writer.key("visible").boolean(window.is_visible());
  writer.end_object();
  return tauri::RawJson(writer.dump());
}

TAURI_ASYNC_COMMAND(slow_square, (int, value)) {
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  return value * value;
}

TAURI_COMMAND(self_test_report, (tauri::AppHandle, app), (std::string, message)) {
  std::cout << "[self-test] " << message << std::endl;
  const int count = ++g_self_test_reports;
  if (count >= 14) {
    app.exit(0);
  }
}

TAURI_COMMAND(self_test_fail, (tauri::AppHandle, app), (std::string, message)) {
  std::cerr << "[self-test] FAILED: " << message << std::endl;
  app.exit(1);
}

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--self-test") g_self_test = true;
  }

  auto context = [] {
#if defined(TAURI_HELLO_EMBEDDED_ASSETS)
    auto embedded = tauri::Context::from_json(*tauri_embedded_config());
    if (!embedded) return embedded;
    embedded->set_asset_resolver(tauri::AssetResolver::from_table(tauri_embedded_assets()));
    return embedded;
#else
    return tauri::Context::from_config_file("tauri.conf.json");
#endif
  }();
  if (!context) {
    std::cerr << "failed to load tauri.conf.json: " << context.error().message() << std::endl;
    return 1;
  }

  tauri::Builder builder;
  tauri::Menu menu = tauri::Menu::with_items(
      {tauri::MenuItem::submenu(
           "App",
           {tauri::MenuItem::normal("about", "About HelloTauri"), tauri::MenuItem::separator_item(),
            tauri::MenuItem::normal("custom-action", "Custom Action", "CmdOrCtrl+K"),
            tauri::MenuItem::separator_item(),
            tauri::MenuItem::normal("quit", "Quit", "CmdOrCtrl+Q")}),
       tauri::MenuItem::submenu(
           "Edit",
           {tauri::MenuItem::normal("undo", "Undo", "CmdOrCtrl+Z"),
            tauri::MenuItem::normal("redo", "Redo", "CmdOrCtrl+Shift+Z"),
            tauri::MenuItem::separator_item(), tauri::MenuItem::normal("cut", "Cut", "CmdOrCtrl+X"),
            tauri::MenuItem::normal("copy", "Copy", "CmdOrCtrl+C"),
            tauri::MenuItem::normal("paste", "Paste", "CmdOrCtrl+V")})});

  tauri::TrayIconOptions tray;
  tray.id = "main";
  tray.tooltip = "HelloTauri (tauri-cpp)";
  tray.menu = tauri::Menu::with_items({tauri::MenuItem::normal("tray-show", "Show window"),
                                       tauri::MenuItem::normal("tray-hide", "Hide window"),
                                       tauri::MenuItem::separator_item(),
                                       tauri::MenuItem::normal("quit", "Quit")});

  builder.menu(std::move(menu))
      .on_menu_event([](tauri::AppHandle& app, const std::string& id) {
        std::cout << "[menu] " << id << std::endl;
        if (id == "about") {
          app.emit("about-requested", std::string("HelloTauri 0.1.0"));
        }
      })
      .tray(tray)
      .on_tray_icon_event([](tauri::AppHandle& app, const tauri::TrayIconEvent& event) {
        (void)app;
        std::cout << "[tray] click" << std::endl;
        (void)event;
      })
      .global_shortcut("CmdOrCtrl+Shift+T",
                       [] { std::cout << "[shortcut] CmdOrCtrl+Shift+T pressed" << std::endl; })
      .plugin(std::make_shared<tauri::plugins::FsPlugin>())
      .plugin(std::make_shared<tauri::plugins::DialogPlugin>())
      .plugin(std::make_shared<tauri::plugins::ClipboardPlugin>())
      .plugin(std::make_shared<tauri::plugins::ShellPlugin>())
      .plugin(std::make_shared<tauri::plugins::UpdaterPlugin>())
      .invoke_handler(
          tauri::generate_handler<greet, add_numbers, bump_counter, counter_value, window_info,
                                  slow_square, self_test_report, self_test_fail>())
      .manage(Counter{})
      .log_level("info")
      .setup([](tauri::AppHandle& app) {
        app.emit("app-ready", std::string("tauri-cpp is ready"));
        if (g_self_test) {
          // Fail the test if the frontend does not report back in time. Poll in
          // short intervals so a successful run does not wait for the timeout.
          tauri::async_runtime::spawn([app]() {
            for (int attempt = 0; attempt < 100; ++attempt) {
              std::this_thread::sleep_for(std::chrono::milliseconds(250));
              if (g_self_test_reports.load() >= 14) return;
            }
            std::cerr << "[self-test] timed out waiting for the webview" << std::endl;
            app.exit(2);
          });
        }
      })
      .on_page_load([](tauri::Webview& webview, const tauri::PageLoadPayload& payload) {
        std::cout << "[page-load] " << payload.url() << " "
                  << (payload.event() == tauri::PageLoadPayload::Event::Finished ? "finished"
                                                                                 : "started")
                  << std::endl;
        if (payload.event() != tauri::PageLoadPayload::Event::Finished) return;
        if (!g_self_test) return;
        webview.eval(R"JS(
          (async () => {
            const report = (m) => window.__TAURI__.invoke('self_test_report', { message: m });
            const fail = (m) => window.__TAURI__.invoke('self_test_fail', { message: m });
            try {
              const bodyText = document.body ? document.body.innerText.trim() : '';
              if (bodyText.indexOf('Not Found') === 0) {
                throw new Error('the asset server returned Not Found');
              }
              const greeting = await window.__TAURI__.invoke('greet', { name: 'Tauri' });
              await report('greet -> ' + greeting);

              const sum = await window.__TAURI__.invoke('add_numbers', { a: 20, b: 22 });
              await report('add_numbers -> ' + sum);

              const before = await window.__TAURI__.invoke('counter_value', {});
              await window.__TAURI__.invoke('bump_counter', {});
              const after = await window.__TAURI__.invoke('counter_value', {});
              await report('state counter -> ' + before + ' then ' + after);

              const info = await window.__TAURI__.invoke('window_info', {});
              await report('window -> ' + JSON.stringify(info));

              const version = await window.__TAURI__.app.version();
              const name = await window.__TAURI__.app.name();
              await report('app -> ' + name + ' ' + version);

              const square = await window.__TAURI__.invoke('slow_square', { value: 9 });
              await report('async command -> ' + square);

              const eventPromise = new Promise((resolve) => {
                window.__TAURI__.listen('backend-ping', (event) => resolve(event.payload));
              });
              await window.__TAURI__.emit('frontend-ping', { from: 'webview' });
              const payload = await Promise.race([
                eventPromise,
                new Promise((_, reject) => setTimeout(() => reject(new Error('event timeout')), 3000))
              ]);
              await report('event round trip -> ' + JSON.stringify(payload));

              await window.__TAURI__.window.getCurrent().setTitle('Hello, Tauri C++ (self-test)');
              const title = await window.__TAURI__.window.getCurrent().title();
              await report('window title -> ' + title);

              const fs = window.__TAURI__.fs;
              await fs.writeTextFile('tauri-cpp-selftest.txt', 'fs plugin round trip', { baseDir: 'Temp' });
              const fileText = await fs.readTextFile('tauri-cpp-selftest.txt', { baseDir: 'Temp' });
              const listing = await fs.readDir('', { baseDir: 'Temp' });
              await fs.remove('tauri-cpp-selftest.txt', { baseDir: 'Temp' });
              await report('fs -> ' + fileText + ' (temp entries: ' + listing.length + ')');

              let scopeText = 'capability -> denied as expected';
              try {
                await fs.writeTextFile('tauri-cpp-denied.txt', 'x', { baseDir: 'Home' });
                scopeText = 'capability -> NOT denied';
              } catch (error) {
                scopeText = 'capability -> denied as expected';
              }
              await report(scopeText);

              const clipboard = window.__TAURI__.clipboard;
              await clipboard.writeText('tauri-cpp clipboard round trip');
              const clipboardText = await clipboard.readText();
              await report('clipboard -> ' + clipboardText);

              const menuEvent = new Promise((resolve) => {
                window.__TAURI__.listen('menu', (event) => resolve(event.payload));
              });
              await window.__TAURI__.menu.click('custom-action');
              const menuPayload = await Promise.race([
                menuEvent,
                new Promise((_, reject) => setTimeout(() => reject(new Error('menu timeout')), 3000))
              ]);
              await report('menu -> ' + JSON.stringify(menuPayload));

              const update = await window.__TAURI__.updater.check();
              await report('updater -> ' + (update ? update.version : 'up to date'));

              let windowMenuText = '';
              try {
                const activeWindow = window.__TAURI__.window.getCurrent();
                await activeWindow.setMenu([{ id: 'win-action', text: 'Window Action' }]);
                const windowMenuEvent = new Promise((resolve) => {
                  window.__TAURI__.listen('menu', (event) => {
                    if (event.payload && event.payload.window) resolve(event.payload);
                  });
                });
                await window.__TAURI__.menu.click('win-action', 'main');
                const windowMenuPayload = await Promise.race([
                  windowMenuEvent,
                  new Promise((_, reject) => setTimeout(() => reject(new Error('window menu timeout')), 3000))
                ]);
                windowMenuText = 'window menu -> ' + JSON.stringify(windowMenuPayload);
              } catch (error) {
                windowMenuText = 'window menu -> unsupported (' + error.message + ')';
              }
              await report(windowMenuText);
            } catch (error) {
              await fail(String(error && error.message ? error.message : error));
            }
          })();
        )JS");
      })
      .on_window_event([](tauri::Window& window, const tauri::WindowEvent& event) {
        (void)window;
        (void)event;
      });

  // Echo events originating from the frontend back to the page.
  auto app = builder.build(*context);
  if (!app) {
    std::cerr << "failed to build the application: " << app.error().message() << '\n';
    return 1;
  }

  const tauri::EventId ping_listener =
      app->handle().listen("frontend-ping", [handle = app->handle()](const tauri::Event& event) {
        handle.emit("backend-ping", tauri::RawJson(event.payload()));
      });
  (void)ping_listener;

  const auto status = app->run();
  if (!status) {
    std::cerr << "application failed: " << status.error().message() << std::endl;
    return 1;
  }
  return app->exit_code();
}
