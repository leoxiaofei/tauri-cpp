// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Async runtime, mirroring `tauri::async_runtime` (tokio in Rust, asio here).
#pragma once

#include <cstddef>
#include <functional>
#include <utility>

namespace tauri::async_runtime {

/// Starts the worker pool. Idempotent. `threads == 0` selects
/// `max(1, hardware_concurrency)`.
void start(std::size_t threads = 0);

/// Stops the worker pool, waiting for in-flight tasks.
void shutdown();

/// Number of worker threads (0 before `start`).
[[nodiscard]] std::size_t thread_count();

/// Runs `task` on the worker pool.
void spawn(std::function<void()> task);

/// Convenience overload; only allocates for the type-erased wrapper.
template <typename F>
void spawn(F&& task) {
  spawn(std::function<void()>(std::forward<F>(task)));
}

/// Installs the main thread executor (set by the runtime/event loop).
using MainThreadExecutor = std::function<void(std::function<void()>)>;
void set_main_thread_executor(MainThreadExecutor executor);

/// Runs `task` on the main thread. When no executor is installed the task runs
/// inline (useful for tests).
void run_on_main_thread(std::function<void()> task);

}  // namespace tauri::async_runtime
