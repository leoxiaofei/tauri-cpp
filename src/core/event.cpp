// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "tauri/event.hpp"

#include <algorithm>
#include <utility>

#include <spdlog/spdlog.h>

#include "tauri/log.hpp"

namespace tauri {
namespace {

bool label_kind_matches(EventTarget::Kind listener, EventTarget::Kind emitter) {
  if (listener == EventTarget::Kind::AnyLabel || emitter == EventTarget::Kind::AnyLabel) {
    return true;
  }
  return listener == emitter;
}

}  // namespace

EventTarget EventTarget::app() noexcept { return EventTarget(Kind::App, {}); }

EventTarget EventTarget::labeled(std::string label) {
  return EventTarget(Kind::AnyLabel, std::move(label));
}

EventTarget EventTarget::window(std::string label) {
  return EventTarget(Kind::Window, std::move(label));
}

EventTarget EventTarget::webview(std::string label) {
  return EventTarget(Kind::Webview, std::move(label));
}

EventTarget EventTarget::webview_window(std::string label) {
  return EventTarget(Kind::WebviewWindow, std::move(label));
}

bool EventTarget::matches(const EventTarget& listener) const noexcept {
  if (kind_ == Kind::Any || listener.kind_ == Kind::Any) return true;
  if (kind_ == Kind::AnyLabel || listener.kind_ == Kind::AnyLabel) {
    return label_ == listener.label_;
  }
  return kind_ == listener.kind_ && label_ == listener.label_;
}

std::string EventTarget::to_string() const {
  switch (kind_) {
    case Kind::Any: return "any";
    case Kind::AnyLabel: return "label:" + label_;
    case Kind::App: return "app";
    case Kind::Window: return "window:" + label_;
    case Kind::Webview: return "webview:" + label_;
    case Kind::WebviewWindow: return "webview-window:" + label_;
  }
  return "unknown";
}

Result<void> Listeners::validate_event_name(std::string_view event) {
  if (event.empty()) {
    return unexpected(Error::generic("event name cannot be empty"));
  }
  for (char c : event) {
    const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '/' || c == ':' || c == '_';
    if (!allowed) {
      return unexpected(
          Error::generic("only alphanumeric, '-', '/', ':', '_' permitted for "
                         "event names: \"" +
                         std::string(event) + "\""));
    }
  }
  return {};
}

EventId Listeners::listen(std::string event, EventHandler handler, EventTarget target, bool once) {
  if (event.empty() || !handler) return 0;
  std::unique_lock<std::shared_mutex> lock(mutex_);
  const EventId id = next_id_++;
  entries_.emplace(id, Entry{std::move(event), std::move(target), std::move(handler), once});
  by_event_[entries_.at(id).event].push_back(id);
  return id;
}

bool Listeners::unlisten(EventId id) {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  auto it = entries_.find(id);
  if (it == entries_.end()) return false;
  auto list = by_event_.find(it->second.event);
  if (list != by_event_.end()) {
    auto& ids = list->second;
    ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
    if (ids.empty()) by_event_.erase(list);
  }
  entries_.erase(it);
  return true;
}

void Listeners::emit(const EmitArgs& args, const EventTarget& target) {
  std::vector<std::pair<EventId, EventHandler>> matched;
  {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto list = by_event_.find(args.event());
    if (list == by_event_.end()) return;
    matched.reserve(list->second.size());
    for (EventId id : list->second) {
      auto it = entries_.find(id);
      if (it == entries_.end()) continue;
      if (!target.matches(it->second.target)) continue;
      matched.emplace_back(id, it->second.handler);
    }
  }

  if (matched.empty()) return;

  // Fire outside the lock; handlers may register or remove listeners.
  for (auto& [id, handler] : matched) {
    Event event(id, args.event(), args.payload());
    try {
      handler(event);
    } catch (const std::exception& error) {
      tauri::logger()->error("event listener failed: {}", error.what());
    } catch (...) {
      tauri::logger()->error("event listener failed with an unknown exception");
    }
  }

  // Collect one-shot listeners and remove them.
  std::unique_lock<std::shared_mutex> lock(mutex_);
  for (auto& [id, handler] : matched) {
    auto it = entries_.find(id);
    if (it != entries_.end() && it->second.once) {
      auto list = by_event_.find(it->second.event);
      if (list != by_event_.end()) {
        auto& ids = list->second;
        ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
        if (ids.empty()) by_event_.erase(list);
      }
      entries_.erase(it);
    }
  }
}

std::size_t Listeners::listener_count() const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  return entries_.size();
}

std::size_t Listeners::listener_count(std::string_view event) const {
  std::shared_lock<std::shared_mutex> lock(mutex_);
  auto it = by_event_.find(std::string(event));
  return it == by_event_.end() ? 0 : it->second.size();
}

void Listeners::clear() {
  std::unique_lock<std::shared_mutex> lock(mutex_);
  entries_.clear();
  by_event_.clear();
}

}  // namespace tauri
