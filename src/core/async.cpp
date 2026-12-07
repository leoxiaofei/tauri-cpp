// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "tauri/async.hpp"

#include <spdlog/spdlog.h>
#include <asio/post.hpp>
#include <asio/thread_pool.hpp>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#include "tauri/log.hpp"

namespace tauri::async_runtime {
namespace {

std::mutex g_mutex;
std::unique_ptr<asio::thread_pool> g_pool;
std::atomic<std::size_t> g_threads{0};
MainThreadExecutor g_main_thread_executor;

}  // namespace

void start(std::size_t threads) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pool) return;
  if (threads == 0) {
    threads = std::max<std::size_t>(1, std::thread::hardware_concurrency());
  }
  g_pool = std::make_unique<asio::thread_pool>(threads);
  g_threads.store(threads, std::memory_order_relaxed);
  logger()->debug("async runtime started with {} threads", threads);
}

void shutdown() {
  std::unique_ptr<asio::thread_pool> pool;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    pool = std::move(g_pool);
    g_threads.store(0, std::memory_order_relaxed);
  }
  if (pool) pool->join();
}

std::size_t thread_count() { return g_threads.load(std::memory_order_relaxed); }

void spawn(std::function<void()> task) {
  start();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_pool) {
    // Runtime was shut down; run inline as a safe fallback.
    task();
    return;
  }
  asio::post(*g_pool, std::move(task));
}

void set_main_thread_executor(MainThreadExecutor executor) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_main_thread_executor = std::move(executor);
}

void run_on_main_thread(std::function<void()> task) {
  MainThreadExecutor executor;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    executor = g_main_thread_executor;
  }
  if (executor) {
    executor(std::move(task));
  } else {
    logger()->warn("no main thread executor installed; running inline");
    task();
  }
}

}  // namespace tauri::async_runtime
