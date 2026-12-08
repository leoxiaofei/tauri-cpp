// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Error type and Result alias modeled after `tauri::Error` / `tauri::Result`.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <tl/expected.hpp>

namespace tauri {

/// Error categories mirroring the most commonly matched variants of
/// `tauri::Error` in the Rust implementation.
enum class ErrorKind : std::uint8_t {
  Generic = 0,
  Json,
  InvalidArgs,
  Io,
  NotFound,
  Webview,
  Window,
  Runtime,
  Permission,
  Plugin,
  Unsupported,
};

/// A lightweight error object (`std::string` + category), usable both as a
/// return value and as a thrown exception.
class Error : public std::runtime_error {
 public:
  Error(ErrorKind kind, std::string message)
      : std::runtime_error(message), kind_(kind), message_(std::move(message)) {}

  Error(const Error& other) = default;
  Error(Error&& other) noexcept = default;
  Error& operator=(const Error& other) = default;
  Error& operator=(Error&& other) noexcept = default;
  ~Error() override = default;

  [[nodiscard]] ErrorKind kind() const noexcept { return kind_; }
  [[nodiscard]] const std::string& message() const noexcept { return message_; }

  static Error generic(std::string message) {
    return Error(ErrorKind::Generic, std::move(message));
  }
  static Error json(std::string message) { return Error(ErrorKind::Json, std::move(message)); }
  static Error invalid_args(std::string message) {
    return Error(ErrorKind::InvalidArgs, std::move(message));
  }
  static Error io(std::string message) { return Error(ErrorKind::Io, std::move(message)); }
  static Error not_found(std::string message) {
    return Error(ErrorKind::NotFound, std::move(message));
  }
  static Error webview(std::string message) {
    return Error(ErrorKind::Webview, std::move(message));
  }
  static Error window(std::string message) { return Error(ErrorKind::Window, std::move(message)); }
  static Error runtime(std::string message) {
    return Error(ErrorKind::Runtime, std::move(message));
  }
  static Error permission(std::string message) {
    return Error(ErrorKind::Permission, std::move(message));
  }
  static Error unsupported(std::string message) {
    return Error(ErrorKind::Unsupported, std::move(message));
  }

 private:
  ErrorKind kind_;
  std::string message_;
};

/// `tauri::Result<T>` mirrors Rust's `Result<T, tauri::Error>`.
template <typename T>
using Result = tl::expected<T, Error>;

/// `Result<void>` counterpart.
using Status = tl::expected<void, Error>;

/// Construct an unexpected error result.
inline tl::unexpected<Error> unexpected(Error error) {
  return tl::make_unexpected(std::move(error));
}

namespace detail {
[[noreturn]] inline void throw_error(Error error) { throw error; }
}  // namespace detail

/// Helper to propagate errors early: `TAURI_TRY(value, expr);`
/// Declares `value` bound to the successful result of `expr`; on error returns
/// `unexpected(...)` from the enclosing function.
#define TAURI_TRY(var, expr)                               \
  auto&& __tauri_try_##var = (expr);                       \
  if (!__tauri_try_##var) {                                \
    return ::tauri::unexpected(__tauri_try_##var.error()); \
  }                                                        \
  auto&& var = std::move(*__tauri_try_##var)

/// Like `TAURI_TRY` but for `Result<void>` expressions.
#define TAURI_TRY_VOID(expr)                                  \
  do {                                                        \
    auto&& __tauri_try_status = (expr);                       \
    if (!__tauri_try_status) {                                \
      return ::tauri::unexpected(__tauri_try_status.error()); \
    }                                                         \
  } while (false)

/// Unwrap a `Result<T>` or throw the error.
template <typename T>
T unwrap(Result<T>&& result) {
  if (!result) {
    detail::throw_error(result.error());
  }
  return std::move(*result);
}

template <typename T>
T& unwrap(Result<T&>&& result) {
  if (!result) {
    detail::throw_error(result.error());
  }
  return *result;
}

}  // namespace tauri
