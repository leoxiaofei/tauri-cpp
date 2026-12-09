// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// IPC primitives, mirroring `tauri::ipc`.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tauri/error.hpp"
#include "tauri/json.hpp"

namespace tauri {

using HeaderMap = std::unordered_map<std::string, std::string>;

/// Possible values of an IPC payload (`tauri::ipc::InvokeBody`).
class InvokeBody {
 public:
  InvokeBody() = default;

  static InvokeBody from_json(Json document) {
    InvokeBody body;
    body.kind_ = Kind::Json;
    body.json_ = std::move(document);
    return body;
  }

  static InvokeBody from_raw(std::vector<std::uint8_t> bytes) {
    InvokeBody body;
    body.kind_ = Kind::Raw;
    body.raw_ = std::move(bytes);
    return body;
  }

  [[nodiscard]] bool is_json() const noexcept { return kind_ == Kind::Json; }
  [[nodiscard]] bool is_raw() const noexcept { return kind_ == Kind::Raw; }

  /// The JSON payload; invalid when the body is raw bytes.
  [[nodiscard]] JsonRef json() const noexcept { return json_.ref(); }
  [[nodiscard]] const std::vector<std::uint8_t>& raw() const noexcept { return raw_; }
  [[nodiscard]] const Json& document() const noexcept { return json_; }

 private:
  enum class Kind { Json, Raw } kind_ = Kind::Json;
  Json json_;
  std::vector<std::uint8_t> raw_;
};

/// An error returned from a command, mirroring `tauri::ipc::InvokeError`.
class InvokeError {
 public:
  explicit InvokeError(Json value) : value_(std::move(value)) {}

  /// Error from arbitrary bytes: tries JSON first, falls back to a string.
  static InvokeError from_message(std::string_view message);

  static InvokeError from_error(const std::exception& error) { return from_message(error.what()); }

  [[nodiscard]] const Json& value() const noexcept { return value_; }
  [[nodiscard]] std::string to_string() const { return value_.dump(); }

 private:
  Json value_;
};

/// A fully serialized command response (`tauri::ipc::Response`).
struct Response {
  bool ok = true;
  std::string body = "null";
  std::string mime = "application/json";

  static Response from_json(std::string body) {
    Response response;
    response.ok = true;
    response.body = std::move(body);
    return response;
  }

  static Response from_raw(std::string bytes) {
    Response response;
    response.ok = true;
    response.body = std::move(bytes);
    response.mime = "application/octet-stream";
    return response;
  }

  static Response err(InvokeError error) {
    Response response;
    response.ok = false;
    response.body = error.to_string();
    return response;
  }

  static Response err(std::string message) { return err(InvokeError::from_message(message)); }
};

/// Sends a response back to the invoking webview. Sync commands send
/// immediately; async commands keep a copy and respond from a worker thread.
class ResponseSender {
 public:
  using Sink = std::function<void(Response)>;

  ResponseSender() = default;
  explicit ResponseSender(Sink sink) : sink_(std::move(sink)) {}

  void send(Response response) const {
    if (sink_) {
      sink_(std::move(response));
    }
  }

  [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(sink_); }

 private:
  Sink sink_;
};

/// The invoke request, mirroring `tauri::ipc::Request`.
class Request {
 public:
  Request() = default;

  /// Owns `document` and keeps `body` as a view into it. This is the zero-copy
  /// path used by AppCore::handle_ipc_message; async commands can safely keep
  /// a copy of the Request after the IPC parse document goes out of scope.
  Request(Json document, JsonRef body, const HeaderMap* headers)
      : document_(std::move(document)), body_(body), headers_(headers) {}

  /// Compatibility constructor: copies the referenced value into an owned
  /// document before creating the view.
  Request(JsonRef body, const HeaderMap* headers)
      : Request(own_document(body), JsonRef{}, headers) {
    body_ = document_.ref();
  }

  [[nodiscard]] JsonRef body() const noexcept { return body_; }
  [[nodiscard]] const HeaderMap& headers() const noexcept {
    static const HeaderMap empty;
    return headers_ ? *headers_ : empty;
  }

 private:
  static Json own_document(const JsonRef& body) {
    JsonWriter writer;
    if (body.valid()) {
      Codec<JsonRef>::to_json(writer, body);
    } else {
      writer.null();
    }
    auto parsed = Json::parse(writer.dump());
    return parsed ? std::move(*parsed) : Json{};
  }

  Json document_;
  JsonRef body_;
  const HeaderMap* headers_ = nullptr;
};

/// A decoded IPC invocation.
struct Invoke {
  std::string command;
  Json payload;
  HeaderMap headers;
  std::uint32_t callback_id = 0;
  std::uint32_t error_id = 0;
  std::string url;
};

namespace detail {

/// Serializes the return value of a command into a `Response`.
template <typename T>
Response make_response(T&& value) {
  JsonWriter writer;
  writer.value(std::forward<T>(value));
  return Response::from_json(writer.dump());
}

inline Response make_response() { return Response::from_json("null"); }

/// Calls a command body and sends its serialized result, including `void`.
template <typename F>
void run_and_send(F&& call, const ResponseSender& sender) {
  using R = std::invoke_result_t<F&>;
  if constexpr (std::is_void_v<R>) {
    call();
    sender.send(Response::from_json("null"));
  } else {
    sender.send(make_response(call()));
  }
}

}  // namespace detail

}  // namespace tauri
