// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Event system, mirroring `tauri::Emitter`, `tauri::Listener`, `tauri::Event`.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "tauri/error.hpp"

namespace tauri {

/// Unique identifier of an event listener.
using EventId = std::uint32_t;

/// The target of an event, mirroring `tauri::EventTarget`.
class EventTarget {
 public:
  enum class Kind { Any, AnyLabel, App, Window, Webview, WebviewWindow };

  /// `Any` target: matches every listener.
  EventTarget() noexcept = default;

  static EventTarget any() noexcept { return EventTarget(); }
  static EventTarget app() noexcept;
  static EventTarget labeled(std::string label);
  static EventTarget window(std::string label);
  static EventTarget webview(std::string label);
  static EventTarget webview_window(std::string label);

  [[nodiscard]] Kind kind() const noexcept { return kind_; }
  [[nodiscard]] const std::string& label() const noexcept { return label_; }
  [[nodiscard]] bool is_any() const noexcept { return kind_ == Kind::Any; }

  bool operator==(const EventTarget& other) const noexcept {
    return kind_ == other.kind_ && label_ == other.label_;
  }

  /// Whether an event emitted for this target reaches a listener registered for
  /// `listener`.
  [[nodiscard]] bool matches(const EventTarget& listener) const noexcept;

  [[nodiscard]] std::string to_string() const;

 private:
  EventTarget(Kind kind, std::string label) : kind_(kind), label_(std::move(label)) {}

  Kind kind_ = Kind::Any;
  std::string label_;
};

/// A serialized event payload, mirroring `tauri::EmitArgs`.
class EmitArgs {
 public:
  EmitArgs() = default;
  EmitArgs(std::string event, std::string payload_json)
      : event_(std::move(event)), payload_(std::move(payload_json)) {}

  template <typename T>
  static EmitArgs create(std::string event, const T& payload) {
    return EmitArgs(std::move(event), to_json_string(payload));
  }

  [[nodiscard]] const std::string& event() const noexcept { return event_; }
  [[nodiscard]] const std::string& payload() const noexcept { return payload_; }

 private:
  std::string event_;
  std::string payload_;
};

/// An emitted event, mirroring `tauri::Event`.
class Event {
 public:
  Event(EventId id, std::string event, std::string payload)
      : id_(id), event_(std::move(event)), payload_(std::move(payload)) {}

  [[nodiscard]] EventId id() const noexcept { return id_; }
  [[nodiscard]] const std::string& event() const noexcept { return event_; }
  [[nodiscard]] const std::string& payload() const noexcept { return payload_; }

 private:
  EventId id_;
  std::string event_;
  std::string payload_;
};

using EventHandler = std::function<void(const Event&)>;

/// Registry of native (C++) event listeners.
class Listeners {
 public:
  Listeners() = default;
  Listeners(const Listeners&) = delete;
  Listeners& operator=(const Listeners&) = delete;

  /// Registers a listener, returning its id.
  EventId listen(std::string event, EventHandler handler, EventTarget target = EventTarget::any(),
                 bool once = false);

  /// Removes a listener by id.
  bool unlisten(EventId id);

  /// Emits an event to every matching listener.
  void emit(const EmitArgs& args, const EventTarget& target = EventTarget::any());

  /// Number of registered listeners (all events).
  [[nodiscard]] std::size_t listener_count() const;
  [[nodiscard]] std::size_t listener_count(std::string_view event) const;

  /// Removes every listener.
  void clear();

  /// Validates an event name like Tauri does: alphanumeric plus `-`, `/`, `:`,
  /// `_`. Returns an error message when invalid.
  static Result<void> validate_event_name(std::string_view event);

 private:
  struct Entry {
    std::string event;
    EventTarget target;
    EventHandler handler;
    bool once = false;
  };

  mutable std::shared_mutex mutex_;
  std::unordered_map<EventId, Entry> entries_;
  std::unordered_map<std::string, std::vector<EventId>> by_event_;
  EventId next_id_ = 1;
};

}  // namespace tauri
