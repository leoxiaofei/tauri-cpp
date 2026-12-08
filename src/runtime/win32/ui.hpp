// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Win32 application menu bar, tray icons and global shortcuts (internal).
#pragma once

#include <windows.h>

#include <string>

namespace tauri::detail {

/// Tracks a window so menu changes can be applied to every window.
void register_window_for_ui(HWND window);
void unregister_window_for_ui(HWND window);

/// Applies the current application menu (if any and visible) to `window`.
void apply_menu_to_window(HWND window);

/// Dispatches a `WM_COMMAND` menu id (window menu first, then the app menu);
/// returns true when it was a menu command.
bool dispatch_menu_command(HWND window, unsigned command_id);

/// Tries to translate a message through the window/app menu accelerator table.
bool translate_menu_accelerator(MSG* message);

}  // namespace tauri::detail
