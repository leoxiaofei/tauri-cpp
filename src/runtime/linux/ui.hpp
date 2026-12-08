// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// GTK application menu bar, tray icons and global shortcuts (internal).
#pragma once

#include <gtk/gtk.h>

namespace tauri::detail {

/// Tracks a window (and its content box) so menu changes reach every window.
void register_window_for_ui(GtkWidget* window, GtkWidget* box);
void unregister_window_for_ui(GtkWidget* window);

/// Rebuilds/applies the application menu bar inside `box`.
void apply_menu_to_window(GtkWidget* window, GtkWidget* box);

}  // namespace tauri::detail
