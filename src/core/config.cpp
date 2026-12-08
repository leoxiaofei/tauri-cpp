// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "tauri/config.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace tauri {
namespace {

WindowConfig parse_window(const JsonRef& value) {
  WindowConfig window;
  if (!value.is_object()) return window;

  window.label = json_string_or(value, "label", window.label);
  window.url = json_string_or(value, "url", window.url);
  window.title = json_string_or(value, "title", window.title);
  window.width = json_double_or(value, "width", window.width);
  window.height = json_double_or(value, "height", window.height);

  if (auto v = value.get("x"); v.is_number()) window.x = v.as_f64();
  if (auto v = value.get("y"); v.is_number()) window.y = v.as_f64();
  if (auto v = value.get("minWidth"); v.is_number()) window.min_width = v.as_f64();
  if (auto v = value.get("minHeight"); v.is_number()) window.min_height = v.as_f64();
  if (auto v = value.get("maxWidth"); v.is_number()) window.max_width = v.as_f64();
  if (auto v = value.get("maxHeight"); v.is_number()) window.max_height = v.as_f64();

  window.resizable = json_bool_or(value, "resizable", window.resizable);
  window.maximizable = json_bool_or(value, "maximizable", window.maximizable);
  window.minimizable = json_bool_or(value, "minimizable", window.minimizable);
  window.closable = json_bool_or(value, "closable", window.closable);
  window.fullscreen = json_bool_or(value, "fullscreen", window.fullscreen);
  window.focus = json_bool_or(value, "focus", window.focus);
  window.transparent = json_bool_or(value, "transparent", window.transparent);
  window.maximized = json_bool_or(value, "maximized", window.maximized);
  window.visible = json_bool_or(value, "visible", window.visible);
  window.decorations = json_bool_or(value, "decorations", window.decorations);
  window.always_on_top = json_bool_or(value, "alwaysOnTop", window.always_on_top);
  window.always_on_bottom = json_bool_or(value, "alwaysOnBottom", window.always_on_bottom);
  window.content_protected = json_bool_or(value, "contentProtected", window.content_protected);
  window.skip_taskbar = json_bool_or(value, "skipTaskbar", window.skip_taskbar);
  window.center = json_bool_or(value, "center", window.center);
  window.shadow = json_bool_or(value, "shadow", window.shadow);
  window.devtools = json_bool_or(value, "devtools", window.devtools);
  window.zoom_hotkeys_enabled =
      json_bool_or(value, "zoomHotkeysEnabled", window.zoom_hotkeys_enabled);
  window.drag_drop_enabled = json_bool_or(value, "dragDropEnabled", window.drag_drop_enabled);
  window.hidden_title = json_bool_or(value, "hiddenTitle", window.hidden_title);
  window.theme = json_string_or(value, "theme", window.theme);
  window.title_bar_style = json_string_or(value, "titleBarStyle", window.title_bar_style);
  window.background_color = json_string_or(value, "backgroundColor", window.background_color);
  window.additional_browser_args =
      json_string_or(value, "additionalBrowserArgs", window.additional_browser_args);
  window.use_https_scheme = json_bool_or(value, "useHttpsScheme", window.use_https_scheme);
  window.proxy_url = json_string_or(value, "proxyUrl", window.proxy_url);
  return window;
}

}  // namespace

Result<Config> Config::parse(std::string_view text) {
  auto document = Json::parse(text);
  if (!document) return unexpected(document.error());

  const JsonRef root = document->ref();
  if (!root.is_object()) {
    return unexpected(Error::generic("tauri.conf.json must be a JSON object"));
  }

  Config config;
  config.product_name = json_string_or(root, "productName", config.product_name);
  config.version = json_string_or(root, "version", config.version);
  config.identifier = json_string_or(root, "identifier", config.identifier);
  config.main_binary_name = json_string_or(root, "mainBinaryName", "");

  if (auto build = root.get("build"); build.is_object()) {
    config.build.frontend_dist = json_string_or(build, "frontendDist", "");
    config.build.dev_url = json_string_or(build, "devUrl", "");
    config.build.before_dev_command = json_string_or(build, "beforeDevCommand", "");
    config.build.before_build_command = json_string_or(build, "beforeBuildCommand", "");
    config.build.before_bundle_command = json_string_or(build, "beforeBundleCommand", "");
    if (auto folders = build.get("additionalWatchFolders"); folders.is_array()) {
      for (JsonRef folder : folders.elements()) {
        if (folder.is_string()) config.build.additional_watch_folders.emplace_back(folder.str());
      }
    }
  }

  if (auto app = root.get("app"); app.is_object()) {
    if (auto windows = app.get("windows"); windows.is_array()) {
      for (JsonRef window : windows.elements()) {
        config.app.windows.push_back(parse_window(window));
      }
    }
    config.app.with_global_tauri = json_bool_or(app, "withGlobalTauri", false);
    config.app.tray_icon = json_string_or(app, "trayIcon", "");
    config.app.enable_gtk_app_id = json_bool_or(app, "enableGTKAppId", false);
    if (auto security = app.get("security"); security.is_object()) {
      config.app.security.csp = json_string_or(security, "csp", "");
      config.app.security.freeze_prototype = json_bool_or(security, "freezePrototype", false);
      config.app.security.dangerous_disable_asset_csp_modification =
          json_bool_or(security, "dangerousDisableAssetCspModification", false);
      if (auto capabilities = security.get("capabilities"); capabilities.is_array()) {
        for (JsonRef capability : capabilities.elements()) {
          if (capability.is_string()) {
            config.app.capability_refs.emplace_back(capability.str());
            continue;
          }
          auto parsed = Capability::from_json(capability);
          if (!parsed) return unexpected(parsed.error());
          config.app.capability_defs.push_back(std::move(*parsed));
        }
      }
    }
  }

  if (auto bundle = root.get("bundle"); bundle.is_object()) {
    config.bundle.active = json_bool_or(bundle, "active", false);
    config.bundle.publisher = json_string_or(bundle, "publisher", "");
    config.bundle.category = json_string_or(bundle, "category", "");
    config.bundle.short_description = json_string_or(bundle, "shortDescription", "");
    config.bundle.long_description = json_string_or(bundle, "longDescription", "");
    config.bundle.copyright = json_string_or(bundle, "copyright", "");
    auto collect = [&](std::string_view key, std::vector<std::string>& out) {
      if (auto list = bundle.get(key); list.is_array()) {
        for (JsonRef item : list.elements()) {
          if (item.is_string()) out.emplace_back(item.str());
        }
      }
    };
    collect("targets", config.bundle.targets);
    collect("icon", config.bundle.icon);
  }

  config.raw = std::move(*document);
  return config;
}

Result<Config> Config::from_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return unexpected(Error::io("failed to open config file: " + path.string()));
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  auto parsed = parse(buffer.str());
  if (!parsed) return unexpected(parsed.error());
  Config config = std::move(*parsed);

  // Capabilities are JSON files under `<config dir>/capabilities`. When the
  // configuration explicitly lists identifiers only those are enabled; an empty
  // list enables every capability file (Tauri v2 behaviour).
  const std::filesystem::path directory = path.parent_path() / "capabilities";
  std::error_code error;
  std::vector<Capability> loaded;
  if (std::filesystem::is_directory(directory, error)) {
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
      if (error) break;
      if (!entry.is_regular_file()) continue;
      if (entry.path().extension() != ".json") continue;
      std::ifstream capability_file(entry.path(), std::ios::binary);
      if (!capability_file) {
        return unexpected(Error::io("failed to open capability file: " + entry.path().string()));
      }
      std::ostringstream contents;
      contents << capability_file.rdbuf();
      auto document = Json::parse(contents.str());
      if (!document) {
        return unexpected(Error::json("invalid capability file `" + entry.path().string() +
                                      "`: " + document.error().message()));
      }
      const JsonRef root = document->ref();
      const auto load_one = [&loaded](const JsonRef& value) -> Result<void> {
        auto capability = Capability::from_json(value);
        if (!capability) return unexpected(capability.error());
        loaded.push_back(std::move(*capability));
        return {};
      };
      if (root.is_array()) {
        for (JsonRef value : root.elements()) {
          auto result = load_one(value);
          if (!result) {
            return unexpected(Error::json("invalid capability file `" + entry.path().string() +
                                          "`: " + result.error().message()));
          }
        }
      } else {
        auto result = load_one(root);
        if (!result) {
          return unexpected(Error::json("invalid capability file `" + entry.path().string() +
                                        "`: " + result.error().message()));
        }
      }
    }
  }

  const auto append_unique = [&config](Capability capability) {
    for (const auto& existing : config.app.capability_defs) {
      if (existing.identifier == capability.identifier) return;
    }
    config.app.capability_defs.push_back(std::move(capability));
  };

  if (!config.app.capability_refs.empty()) {
    for (const auto& reference : config.app.capability_refs) {
      auto it = std::find_if(loaded.begin(), loaded.end(), [&](const Capability& capability) {
        return capability.identifier == reference;
      });
      if (it == loaded.end()) {
        return unexpected(Error::invalid_args("capability `" + reference + "` is not defined in `" +
                                              directory.string() + "`"));
      }
      append_unique(*it);
    }
  } else {
    for (auto& capability : loaded) append_unique(std::move(capability));
  }

  return config;
}

const WindowConfig* Config::window_config(std::string_view label) const {
  for (const auto& window : app.windows) {
    if (window.label == label) return &window;
  }
  return nullptr;
}

}  // namespace tauri
