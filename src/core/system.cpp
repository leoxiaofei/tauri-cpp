// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// C++ entry points to the platform services behind the `shell` and `dialog`
// plugins.

#include "tauri/system.hpp"

#include "runtime_common.hpp"

namespace tauri::system {

Result<void> open(const std::string& target) { return detail::shell_open(target); }

Result<std::string> save_dialog(const SaveDialog& options) {
  detail::FileDialogOptions native;
  native.title = options.title;
  native.default_path = options.default_path;
  native.filters = options.filters;
  return detail::dialog_save(native);
}

Result<void> message_box(const std::string& title, const std::string& message,
                         const std::string& kind) {
  return detail::dialog_message(title, message, kind);
}

}  // namespace tauri::system
