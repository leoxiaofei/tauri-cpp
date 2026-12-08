// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// Command registry and the `TAURI_COMMAND` macro family, mirroring
// `#[tauri::command]` + `tauri::generate_handler!`.
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tauri/async.hpp"
#include "tauri/detail/preprocessor.hpp"
#include "tauri/error.hpp"
#include "tauri/ipc.hpp"
#include "tauri/json.hpp"
#include "tauri/state.hpp"

namespace tauri {

class AppHandle;
class WebviewWindow;

/// Everything an injected command argument may need.
struct CommandContext {
  AppHandle* app = nullptr;
  WebviewWindow* window = nullptr;
  StateManager* state = nullptr;
  const Request* request = nullptr;
  /// Label of the window that invoked the command (used by capabilities).
  std::string window_label;
  /// Capability path check; empty when no fs scope applies.
  std::function<bool(const std::filesystem::path&)> path_allowed;
};

using CommandInvoker = void (*)(CommandContext&, const JsonRef&, const ResponseSender&);

/// Registry of IPC commands. Keys are copied into stable storage, so commands
/// can be registered from temporary strings (plugin merging does exactly that).
class CommandRegistry {
 public:
  CommandRegistry() = default;
  CommandRegistry(const CommandRegistry& other) { copy_from(other); }
  CommandRegistry& operator=(const CommandRegistry& other) {
    if (this != &other) {
      clear();
      copy_from(other);
    }
    return *this;
  }
  CommandRegistry(CommandRegistry&&) noexcept = default;
  CommandRegistry& operator=(CommandRegistry&&) noexcept = default;

  void insert(std::string_view name, CommandInvoker invoker) {
    auto existing = commands_.find(name);
    if (existing != commands_.end()) {
      existing->second = invoker;
      return;
    }
    auto owned = std::make_unique<std::string>(name);
    commands_.emplace(std::string_view(*owned), invoker);
    owned_keys_.push_back(std::move(owned));
  }

  /// Dispatches `command`. Returns false when the command is not registered.
  bool invoke(std::string_view command, CommandContext& context, const JsonRef& payload,
              const ResponseSender& sender) const {
    auto it = commands_.find(command);
    if (it == commands_.end()) return false;
    it->second(context, payload, sender);
    return true;
  }

  [[nodiscard]] bool contains(std::string_view command) const {
    return commands_.find(command) != commands_.end();
  }

  [[nodiscard]] std::size_t size() const noexcept { return commands_.size(); }

  void clear() noexcept {
    commands_.clear();
    owned_keys_.clear();
  }

  [[nodiscard]] const std::unordered_map<std::string_view, CommandInvoker>& entries() const {
    return commands_;
  }

 private:
  void copy_from(const CommandRegistry& other) {
    for (const auto& [name, invoker] : other.commands_) insert(name, invoker);
  }

  // `owned_keys_` owns the key storage; the map only keeps views into it, so
  // command dispatch performs no allocation.
  std::unordered_map<std::string_view, CommandInvoker> commands_;
  std::vector<std::unique_ptr<std::string>> owned_keys_;
};

namespace detail {

struct ArgsEnd {};

template <typename T>
struct is_state : std::false_type {};

template <typename U>
struct is_state<State<U>> : std::true_type {};

template <typename T>
struct state_traits;
template <typename U>
struct state_traits<State<U>> {
  using value_type = U;
};

template <typename S, typename Ctx>
S decode_state_arg(Ctx& ctx) {
  using V = typename state_traits<S>::value_type;
  return ctx.state->template get<V>();
}

/// Decodes one command argument. Injected parameters (app handle, window,
/// managed state, request) are resolved from the context; everything else is
/// deserialized from the payload field named after the parameter.
template <typename T, typename Ctx>
T decode_arg(Ctx& ctx, const JsonRef& payload, std::string_view name) {
  using D = std::remove_cv_t<std::remove_reference_t<T>>;
  static_assert(!std::is_reference_v<T>,
                "command arguments are taken by value (State<T>, AppHandle, "
                "WebviewWindow and Request are cheap copyable handles)");
  if constexpr (std::is_same_v<D, AppHandle>) {
    if (ctx.app == nullptr) throw Error::runtime("AppHandle is not available");
    return *ctx.app;
  } else if constexpr (std::is_same_v<D, WebviewWindow>) {
    if (ctx.window == nullptr) throw Error::runtime("WebviewWindow is not available");
    return *ctx.window;
  } else if constexpr (std::is_same_v<D, Request>) {
    if (ctx.request == nullptr) throw Error::runtime("Request is not available");
    return *ctx.request;
  } else if constexpr (is_state<D>::value) {
    if (ctx.state == nullptr) throw Error::runtime("StateManager is not available");
    return decode_state_arg<D>(ctx);
  } else {
    auto member = payload.get(name);
    if (!member.valid()) {
      throw Error::invalid_args("invalid args for command: missing field `" + std::string(name) +
                                "`");
    }
    auto value = from_json<D>(member);
    if (!value) {
      throw Error::invalid_args(std::string("invalid args `") + std::string(name) +
                                "` for command: " + value.error().message());
    }
    return std::move(*value);
  }
}

/// Type-erased thunk stored in the command registry. Templated so that the
/// command body (defined later in the translation unit) is visible when the
/// thunk is instantiated.
template <typename Command>
void command_thunk(CommandContext& context, const JsonRef& payload, const ResponseSender& sender) {
  Command::template invoke_erased<>(context, payload, sender);
}

}  // namespace detail

/// Builds a registry from command structs generated by `TAURI_COMMAND`.
///
///   tauri::Builder builder;
///   builder.invoke_handler(tauri::generate_handler<greet, add_numbers>());
template <typename... Commands>
CommandRegistry generate_handler() {
  CommandRegistry registry;
  (registry.insert(Commands::command_name, &detail::command_thunk<Commands>), ...);
  return registry;
}

namespace detail {

template <auto Function>
void registered_command_entry(CommandContext& context, const JsonRef& arguments,
                              const ResponseSender& sender) {
  try {
    run_and_send([&]() -> decltype(auto) { return Function(context, arguments); }, sender);
  } catch (const std::exception& error) {
    sender.send(Response::err(InvokeError::from_error(error)));
  }
}

}  // namespace detail

/// Registers a plain function as an IPC command. This is the building block
/// used by plugins; the function receives the command context and the raw
/// arguments and may return any codec-supported value.
///
///   tauri::Result<std::string> read_file(tauri::CommandContext&, const JsonRef&);
///   tauri::register_command<read_file>(registry, "read_file");
template <auto Function>
void register_command(CommandRegistry& registry, std::string_view name) {
  registry.insert(name, &detail::registered_command_entry<Function>);
}

}  // namespace tauri

// ---------------------------------------------------------------------------
// Command declaration macros.
// ---------------------------------------------------------------------------

#define TAURI_CMD_PARAM_DECL(pair) TAURI_CMD_PARAM_DECL_ pair
#define TAURI_CMD_PARAM_DECL_(type_, name_) type_ name_,
#define TAURI_CMD_ARG_TYPE(pair) TAURI_CMD_ARG_TYPE_ pair
#define TAURI_CMD_ARG_TYPE_(type_, name_) type_
#define TAURI_CMD_ARG_NAME(pair) TAURI_CMD_ARG_NAME_ pair
#define TAURI_CMD_ARG_NAME_(type_, name_) #name_

#define TAURI_CMD_DECODE(pair) \
  ::tauri::detail::decode_arg<TAURI_CMD_ARG_TYPE(pair)>(__ctx, __payload, TAURI_CMD_ARG_NAME(pair)),
#define TAURI_CMD_DECODES(...) \
  TAURI_PP_FOR_EACH(TAURI_CMD_DECODE, __VA_ARGS__)::tauri::detail::ArgsEnd {}

#define TAURI_CMD_PARAMS(...) \
  TAURI_PP_FOR_EACH(TAURI_CMD_PARAM_DECL, __VA_ARGS__)::tauri::detail::ArgsEnd

/// Declares a synchronous IPC command. Mirrors:
///
///   #[tauri::command]
///   fn greet(name: String, count: u32) -> String { ... }
///
/// C++ counterpart:
///
///   TAURI_COMMAND(greet, (std::string, name), (std::uint32_t, count)) {
///     return std::string("Hello ") + name;
///   }
///   ...
///   .invoke_handler(tauri::generate_handler<greet>());
///
/// Arguments are matched by parameter name against the JS payload object.
/// `AppHandle`, `WebviewWindow`, `Request` and `State<T>` parameters are
/// injected instead of deserialized.
#define TAURI_COMMAND(name, ...)                                                                 \
  template <typename __TauriDummy>                                                               \
  static auto name##__impl(TAURI_CMD_PARAMS(__VA_ARGS__));                                       \
  struct name {                                                                                  \
    static constexpr const char* command_name = #name;                                           \
    template <typename Dummy = void>                                                             \
    static void invoke_erased(::tauri::CommandContext& __ctx, const ::tauri::JsonRef& __payload, \
                              const ::tauri::ResponseSender& __sender) {                         \
      try {                                                                                      \
        ::tauri::detail::run_and_send(                                                           \
            [&]() -> decltype(auto) {                                                            \
              return name##__impl<Dummy>(TAURI_CMD_DECODES(__VA_ARGS__));                        \
            },                                                                                   \
            __sender);                                                                           \
      } catch (const std::exception& __error) {                                                  \
        __sender.send(::tauri::Response::err(::tauri::InvokeError::from_error(__error)));        \
      }                                                                                          \
    }                                                                                            \
  };                                                                                             \
  template <typename __TauriDummy>                                                               \
  static auto name##__impl(TAURI_CMD_PARAMS(__VA_ARGS__))

/// Declares an asynchronous IPC command. The body runs on the async runtime
/// thread pool; the response is delivered back on the main thread.
///
/// Arguments are decoded on the main thread, so they must be copyable. Use
/// `std::string` rather than `std::string_view`.
#define TAURI_ASYNC_COMMAND(name, ...)                                                           \
  template <typename __TauriDummy>                                                               \
  static auto name##__impl(TAURI_CMD_PARAMS(__VA_ARGS__));                                       \
  struct name {                                                                                  \
    static constexpr const char* command_name = #name;                                           \
    template <typename Dummy = void>                                                             \
    static void invoke_erased(::tauri::CommandContext& __ctx, const ::tauri::JsonRef& __payload, \
                              const ::tauri::ResponseSender& __sender) {                         \
      try {                                                                                      \
        auto __args = std::make_tuple(TAURI_CMD_DECODES(__VA_ARGS__));                           \
        ::tauri::async_runtime::spawn([__sender, __args = std::move(__args)]() mutable {         \
          try {                                                                                  \
            std::apply(                                                                          \
                [&__sender](auto&&... __call_args) {                                             \
                  ::tauri::detail::run_and_send(                                                 \
                      [&]() -> decltype(auto) {                                                  \
                        return name##__impl<Dummy>(                                              \
                            std::forward<decltype(__call_args)>(__call_args)...);                \
                      },                                                                         \
                      __sender);                                                                 \
                },                                                                               \
                std::move(__args));                                                              \
          } catch (const std::exception& __error) {                                              \
            __sender.send(::tauri::Response::err(::tauri::InvokeError::from_error(__error)));    \
          }                                                                                      \
        });                                                                                      \
      } catch (const std::exception& __error) {                                                  \
        __sender.send(::tauri::Response::err(::tauri::InvokeError::from_error(__error)));        \
      }                                                                                          \
    }                                                                                            \
  };                                                                                             \
  template <typename __TauriDummy>                                                               \
  static auto name##__impl(TAURI_CMD_PARAMS(__VA_ARGS__))

/// Declares a command that takes no arguments (variadic macros cannot expand to
/// an empty parameter list portably in C++17).
#define TAURI_COMMAND_NO_ARGS(name)                                                              \
  template <typename __TauriDummy>                                                               \
  static auto name##__impl();                                                                    \
  struct name {                                                                                  \
    static constexpr const char* command_name = #name;                                           \
    template <typename Dummy = void>                                                             \
    static void invoke_erased(::tauri::CommandContext& __ctx, const ::tauri::JsonRef& __payload, \
                              const ::tauri::ResponseSender& __sender) {                         \
      (void)__ctx;                                                                               \
      (void)__payload;                                                                           \
      try {                                                                                      \
        ::tauri::detail::run_and_send([&]() -> decltype(auto) { return name##__impl<Dummy>(); }, \
                                      __sender);                                                 \
      } catch (const std::exception& __error) {                                                  \
        __sender.send(::tauri::Response::err(::tauri::InvokeError::from_error(__error)));        \
      }                                                                                          \
    }                                                                                            \
  };                                                                                             \
  template <typename __TauriDummy>                                                               \
  static auto name##__impl()
