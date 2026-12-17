// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Platform services for C++ code: the system browser and native dialogs.
//
// The JavaScript side reaches the same implementations through the `shell`
// and `dialog` plugins. These functions are for C++ code outside IPC, for
// example opening an external link from an `on_navigation` handler.
#pragma once

#include <string>

#include "tauri/error.hpp"

namespace tauri::system {

/// Opens a URL or a file with the default application.
Result<void> open(const std::string& target);

/// Options of the native save dialog.
struct SaveDialog {
  std::string title;
  std::string default_path;
  /// Filter list in the Tauri form: `"Images:png,jpg;Text files:txt,md"`.
  std::string filters;
};

/// Shows the native save dialog. Main thread only; returns an empty string
/// when the dialog is cancelled.
Result<std::string> save_dialog(const SaveDialog& options);

/// Shows a native message box. Main thread only; `kind` is `info`, `warning`
/// or `error`.
Result<void> message_box(const std::string& title, const std::string& message,
                         const std::string& kind = "info");

}  // namespace tauri::system
