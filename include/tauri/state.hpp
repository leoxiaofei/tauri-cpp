// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Managed state, mirroring `tauri::State` / `tauri::StateManager`.
#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <utility>

#include "tauri/error.hpp"

namespace tauri {

template <typename T>
class State;

/// Stores application state keyed by type. Thread-safe: `manage` happens during
/// setup, reads can happen from any command thread.
class StateManager {
 public:
  StateManager() = default;
  StateManager(const StateManager&) = delete;
  StateManager& operator=(const StateManager&) = delete;

  /// Registers a state value. Returns false when the type is already managed.
  template <typename T, typename... Args>
  bool manage(Args&&... args) {
    auto value = std::make_shared<T>(std::forward<Args>(args)...);
    return insert(std::type_index(typeid(T)), std::move(value));
  }

  /// Registers an already constructed state object.
  template <typename T>
  bool manage(T value) {
    auto holder = std::make_shared<T>(std::move(value));
    return insert(std::type_index(typeid(T)), std::move(holder));
  }

  /// Registers a shared state object.
  template <typename T>
  bool manage_shared(std::shared_ptr<T> value) {
    return insert(std::type_index(typeid(T)), std::move(value));
  }

  template <typename T>
  [[nodiscard]] bool contains() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return states_.find(std::type_index(typeid(T))) != states_.end();
  }

  /// Returns the managed state, throwing when it is not registered.
  template <typename T>
  [[nodiscard]] State<T> get() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = states_.find(std::type_index(typeid(T)));
    if (it == states_.end()) {
      throw Error::generic(std::string("state not managed for type `") + typeid(T).name() +
                           "`; call `Builder::manage` first");
    }
    return State<T>(std::static_pointer_cast<T>(it->second));
  }

  template <typename T>
  [[nodiscard]] std::shared_ptr<T> get_shared() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = states_.find(std::type_index(typeid(T)));
    if (it == states_.end()) return nullptr;
    return std::static_pointer_cast<T>(it->second);
  }

  template <typename T>
  [[nodiscard]] std::optional<State<T>> try_get() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = states_.find(std::type_index(typeid(T)));
    if (it == states_.end()) return std::nullopt;
    return State<T>(std::static_pointer_cast<T>(it->second));
  }

  template <typename T>
  bool remove() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    return states_.erase(std::type_index(typeid(T))) > 0;
  }

  [[nodiscard]] std::size_t size() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return states_.size();
  }

 private:
  bool insert(std::type_index type, std::shared_ptr<void> value) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    auto [it, inserted] = states_.emplace(type, std::move(value));
    return inserted;
  }

  mutable std::shared_mutex mutex_;
  std::unordered_map<std::type_index, std::shared_ptr<void>> states_;
};

/// Borrowed handle to managed state, mirroring `tauri::State<'r, T>`.
template <typename T>
class State {
 public:
  /// Preferred constructor: keeps the managed object alive even if the state
  /// is removed while an async command is still running.
  explicit State(std::shared_ptr<T> value) noexcept
      : owner_(std::move(value)), value_(owner_.get()) {}

  /// Compatibility constructor for externally owned objects.
  explicit State(T* value) noexcept : value_(value) {}

  [[nodiscard]] T* inner() const noexcept { return value_; }
  [[nodiscard]] T* operator->() const noexcept { return value_; }
  [[nodiscard]] T& operator*() const noexcept { return *value_; }
  [[nodiscard]] explicit operator bool() const noexcept { return value_ != nullptr; }

 private:
  std::shared_ptr<T> owner_;
  T* value_ = nullptr;
};

}  // namespace tauri
