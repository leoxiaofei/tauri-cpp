// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// JSON layer.
//
// The public surface mirrors `serde_json::Value` usage in Tauri:
//  - `tauri::Json`  owns a parsed document (`serde_json::Value` analog).
//  - `tauri::JsonRef` is a zero-copy view into a document.
//  - `tauri::JsonWriter` builds output without an intermediate DOM.
//  - `tauri::Codec<T>` is the `Serialize`/`Deserialize` analog.
//
// Parsing and serialization are backed by yyjson (MIT), one of the fastest
// C JSON libraries available. yyjson unescapes strings in place, so a
// `JsonRef` string is a plain `std::string_view` into the owned document.
#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <yyjson.h>

#include "tauri/error.hpp"

namespace tauri {

class Json;
class JsonRef;
class JsonWriter;

template <typename T, typename Enable = void>
struct Codec;

template <typename T>
Result<T> from_json(const JsonRef& value);

template <typename T>
void to_json(JsonWriter& writer, const T& value);

/// A non-owning view of a JSON value. Mirrors reading from `serde_json::Value`.
class JsonRef {
 public:
  constexpr JsonRef() noexcept : value_(nullptr) {}
  explicit constexpr JsonRef(const yyjson_val* value) noexcept : value_(value) {}

  [[nodiscard]] constexpr bool valid() const noexcept { return value_ != nullptr; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }

  [[nodiscard]] bool is_null() const noexcept { return !value_ || yyjson_is_null(value_); }
  [[nodiscard]] bool is_bool() const noexcept { return value_ && yyjson_is_bool(value_); }
  [[nodiscard]] bool is_int() const noexcept { return value_ && yyjson_is_int(value_); }
  [[nodiscard]] bool is_uint() const noexcept { return value_ && yyjson_is_uint(value_); }
  [[nodiscard]] bool is_real() const noexcept { return value_ && yyjson_is_real(value_); }
  [[nodiscard]] bool is_number() const noexcept { return value_ && yyjson_is_num(value_); }
  [[nodiscard]] bool is_string() const noexcept { return value_ && yyjson_is_str(value_); }
  [[nodiscard]] bool is_array() const noexcept { return value_ && yyjson_is_arr(value_); }
  [[nodiscard]] bool is_object() const noexcept { return value_ && yyjson_is_obj(value_); }

  /// Number of elements of an array or members of an object.
  [[nodiscard]] std::size_t size() const noexcept {
    if (!value_) return 0;
    if (yyjson_is_arr(value_)) return yyjson_arr_size(value_);
    if (yyjson_is_obj(value_)) return yyjson_obj_size(value_);
    return 0;
  }

  [[nodiscard]] bool empty() const noexcept { return size() == 0; }

  /// View of a string value, valid while the owning document is alive.
  [[nodiscard]] std::string_view str() const {
    if (!is_string()) {
      throw Error::invalid_args(std::string("expected string, found ") + type_name());
    }
    return std::string_view(yyjson_get_str(value_), yyjson_get_len(value_));
  }

  [[nodiscard]] bool as_bool() const {
    if (!is_bool()) throw Error::invalid_args(std::string("expected bool, found ") + type_name());
    return yyjson_get_bool(value_);
  }

  [[nodiscard]] std::int64_t as_i64() const {
    if (is_int()) return yyjson_get_sint(value_);
    if (is_uint()) {
      const auto u = yyjson_get_uint(value_);
      if (u <= static_cast<std::uint64_t>(INT64_MAX)) return static_cast<std::int64_t>(u);
    }
    if (is_real()) {
      const double number = yyjson_get_real(value_);
      if (!std::isfinite(number) || number < static_cast<double>(INT64_MIN) ||
          number > static_cast<double>(INT64_MAX)) {
        throw Error::invalid_args("integer value is out of range");
      }
      return static_cast<std::int64_t>(number);
    }
    throw Error::invalid_args(std::string("expected integer, found ") + type_name());
  }

  [[nodiscard]] std::uint64_t as_u64() const {
    if (is_uint()) return yyjson_get_uint(value_);
    if (is_int()) {
      const auto i = yyjson_get_sint(value_);
      if (i >= 0) return static_cast<std::uint64_t>(i);
    }
    if (is_real()) {
      const double number = yyjson_get_real(value_);
      if (!std::isfinite(number) || number < 0.0 ||
          number > static_cast<double>(UINT64_MAX)) {
        throw Error::invalid_args("unsigned integer value is out of range");
      }
      return static_cast<std::uint64_t>(number);
    }
    throw Error::invalid_args(std::string("expected unsigned integer, found ") + type_name());
  }

  [[nodiscard]] double as_f64() const {
    if (is_real()) return yyjson_get_real(value_);
    if (is_int()) return static_cast<double>(yyjson_get_sint(value_));
    if (is_uint()) return static_cast<double>(yyjson_get_uint(value_));
    throw Error::invalid_args(std::string("expected number, found ") + type_name());
  }

  /// Array element access. Returns an invalid ref when out of bounds.
  [[nodiscard]] JsonRef at(std::size_t index) const noexcept {
    if (!is_array()) return JsonRef{};
    return JsonRef(yyjson_arr_get(value_, index));
  }

  [[nodiscard]] JsonRef operator[](std::size_t index) const noexcept { return at(index); }

  /// Object member lookup. Returns an invalid ref when missing.
  [[nodiscard]] JsonRef get(std::string_view key) const noexcept {
    if (!is_object()) return JsonRef{};
    return JsonRef(yyjson_obj_getn(value_, key.data(), key.size()));
  }

  [[nodiscard]] bool has(std::string_view key) const noexcept { return get(key).valid(); }

  /// Object member lookup or throw `tauri::Error::invalid_args`.
  [[nodiscard]] JsonRef require(std::string_view key) const {
    auto v = get(key);
    if (!v.valid()) {
      throw Error::invalid_args("missing field `" + std::string(key) + "`");
    }
    return v;
  }

  [[nodiscard]] const char* type_name() const noexcept {
    if (!value_) return "null";
    switch (yyjson_get_type(value_)) {
      case YYJSON_TYPE_NULL: return "null";
      case YYJSON_TYPE_BOOL: return "bool";
      case YYJSON_TYPE_NUM:
        return yyjson_get_subtype(value_) == YYJSON_SUBTYPE_REAL ? "number" : "integer";
      case YYJSON_TYPE_STR: return "string";
      case YYJSON_TYPE_ARR: return "array";
      case YYJSON_TYPE_OBJ: return "object";
      default: return "unknown";
    }
  }

  [[nodiscard]] const yyjson_val* raw() const noexcept { return value_; }

  /// Iterate array elements: `for (JsonRef v : ref.elements())`.
  class ArrayIterator {
   public:
    ArrayIterator(const yyjson_val* arr, std::size_t index) : arr_(arr), index_(index) {}
    [[nodiscard]] JsonRef operator*() const noexcept {
      return JsonRef(yyjson_arr_get(arr_, index_));
    }
    ArrayIterator& operator++() noexcept {
      ++index_;
      return *this;
    }
    bool operator!=(const ArrayIterator& other) const noexcept { return index_ != other.index_; }

   private:
    const yyjson_val* arr_;
    std::size_t index_;
  };

  struct ArrayRange {
    const yyjson_val* arr;
    [[nodiscard]] ArrayIterator begin() const { return ArrayIterator(arr, 0); }
    [[nodiscard]] ArrayIterator end() const {
      return ArrayIterator(arr, arr ? yyjson_arr_size(arr) : 0);
    }
  };

  [[nodiscard]] ArrayRange elements() const noexcept {
    return ArrayRange{is_array() ? value_ : nullptr};
  }

  /// Object members as (key, value) pairs.
  [[nodiscard]] std::vector<std::pair<std::string_view, JsonRef>> members() const {
    std::vector<std::pair<std::string_view, JsonRef>> out;
    if (!is_object()) return out;
    out.reserve(size());
    yyjson_obj_iter it = yyjson_obj_iter_with(value_);
    yyjson_val* key = nullptr;
    while ((key = yyjson_obj_iter_next(&it)) != nullptr) {
      out.emplace_back(std::string_view(yyjson_get_str(key), yyjson_get_len(key)),
                       JsonRef(key + 1));
    }
    return out;
  }

 private:
  const yyjson_val* value_;
};

/// Owns a parsed JSON document.
class Json {
 public:
  Json() = default;

  Json(const Json& other) = default;
  Json(Json&& other) noexcept = default;
  Json& operator=(const Json& other) = default;
  Json& operator=(Json&& other) noexcept = default;

  /// Parse JSON text. Returns `Error::json` with byte position on syntax errors.
  static Result<Json> parse(std::string_view text);

  [[nodiscard]] JsonRef ref() const noexcept { return doc_ ? JsonRef(doc_->root()) : JsonRef{}; }
  [[nodiscard]] JsonRef root() const noexcept { return ref(); }
  [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(doc_); }

  /// Serialize to compact JSON.
  [[nodiscard]] std::string dump() const;

  /// Serialize to human-readable JSON (2-space indent).
  [[nodiscard]] std::string dump_pretty() const;

  struct Document {
    yyjson_doc* doc = nullptr;
    ~Document();
    [[nodiscard]] const yyjson_val* root() const noexcept { return yyjson_doc_get_root(doc); }
  };

 private:
  explicit Json(std::shared_ptr<Document> doc) : doc_(std::move(doc)) {}
  std::shared_ptr<Document> doc_;
};

/// Builds JSON output directly (no intermediate DOM), the `Serializer` analog.
class JsonWriter {
 public:
  JsonWriter();
  ~JsonWriter();
  JsonWriter(const JsonWriter&) = delete;
  JsonWriter& operator=(const JsonWriter&) = delete;
  JsonWriter(JsonWriter&& other) noexcept;
  JsonWriter& operator=(JsonWriter&& other) noexcept;

  JsonWriter& begin_object();
  JsonWriter& end_object();
  JsonWriter& begin_array();
  JsonWriter& end_array();

  JsonWriter& key(std::string_view name);
  JsonWriter& null();
  JsonWriter& boolean(bool value);
  JsonWriter& integer(std::int64_t value);
  JsonWriter& uinteger(std::uint64_t value);
  JsonWriter& real(double value);
  JsonWriter& string(std::string_view value);
  /// Insert pre-serialized JSON verbatim (fast path for pass-through payloads).
  JsonWriter& raw_json(std::string_view json);

  template <typename T>
  JsonWriter& value(const T& v) {
    Codec<std::decay_t<T>>::to_json(*this, v);
    return *this;
  }

  /// Serialize and finish. The writer must contain exactly one root value.
  [[nodiscard]] std::string dump() const;

  [[nodiscard]] bool empty() const noexcept { return root_ == nullptr; }

  /// Raw mutable document access for advanced codecs.
  [[nodiscard]] yyjson_mut_doc* mut_doc() const noexcept { return doc_; }
  void push_value(yyjson_mut_val* value);

 private:
  yyjson_mut_val* current_container() const noexcept;
  void check_can_push() const;

  yyjson_mut_doc* doc_;
  yyjson_mut_val* root_;
  std::vector<yyjson_mut_val*> stack_;
  std::string pending_key_;
  bool has_pending_key_ = false;
};

/// Serialize any codec-supported value to a compact JSON string.
template <typename T>
std::string to_json_string(const T& value) {
  JsonWriter writer;
  writer.value(value);
  return writer.dump();
}

template <typename T>
Result<T> from_json_string(std::string_view json) {
  auto doc = Json::parse(json);
  if (!doc) return unexpected(doc.error());
  return from_json<T>(doc->ref());
}

// ---------------------------------------------------------------------------
// Codec: serde-like compile time serialization traits.
// ---------------------------------------------------------------------------

template <typename T>
Result<T> from_json(const JsonRef& value) {
  return Codec<std::decay_t<T>>::from_json(value);
}

template <typename T>
void to_json(JsonWriter& writer, const T& value) {
  Codec<std::decay_t<T>>::to_json(writer, value);
}

template <typename T>
struct Codec<T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>>> {
  static Result<T> from_json(const JsonRef& v) {
    try {
      if constexpr (std::is_floating_point_v<T>) {
        const double number = v.as_f64();
        if (!std::isfinite(number) || number > static_cast<double>(std::numeric_limits<T>::max()) ||
            number < static_cast<double>(std::numeric_limits<T>::lowest())) {
          return unexpected(Error::invalid_args("number is out of range for target type"));
        }
        return static_cast<T>(number);
      } else if constexpr (std::is_signed_v<T>) {
        const auto number = v.as_i64();
        if (number < static_cast<std::int64_t>(std::numeric_limits<T>::min()) ||
            number > static_cast<std::int64_t>(std::numeric_limits<T>::max())) {
          return unexpected(Error::invalid_args("integer is out of range for target type"));
        }
        return static_cast<T>(number);
      } else {
        const auto number = v.as_u64();
        if (number > static_cast<std::uint64_t>(std::numeric_limits<T>::max())) {
          return unexpected(Error::invalid_args("integer is out of range for target type"));
        }
        return static_cast<T>(number);
      }
    } catch (const Error& e) {
      return unexpected(e);
    }
  }
  static void to_json(JsonWriter& w, T value) {
    if constexpr (std::is_floating_point_v<T>) {
      w.real(static_cast<double>(value));
    } else if constexpr (std::is_signed_v<T>) {
      w.integer(static_cast<std::int64_t>(value));
    } else {
      w.uinteger(static_cast<std::uint64_t>(value));
    }
  }
};

template <>
struct Codec<bool> {
  static Result<bool> from_json(const JsonRef& v) {
    if (!v.is_bool()) {
      return unexpected(Error::invalid_args(std::string("expected bool, found ") + v.type_name()));
    }
    return v.as_bool();
  }
  static void to_json(JsonWriter& w, bool value) { w.boolean(value); }
};

template <>
struct Codec<std::string> {
  static Result<std::string> from_json(const JsonRef& v) {
    if (!v.is_string()) {
      return unexpected(
          Error::invalid_args(std::string("expected string, found ") + v.type_name()));
    }
    return std::string(v.str());
  }
  static void to_json(JsonWriter& w, const std::string& value) { w.string(value); }
};

template <>
struct Codec<std::string_view> {
  static Result<std::string_view> from_json(const JsonRef& v) {
    if (!v.is_string()) {
      return unexpected(
          Error::invalid_args(std::string("expected string, found ") + v.type_name()));
    }
    return v.str();
  }
  static void to_json(JsonWriter& w, std::string_view value) { w.string(value); }
};

template <std::size_t N>
struct Codec<const char[N]> {
  static void to_json(JsonWriter& w, const char (&value)[N]) {
    w.string(std::string_view(value, N - 1));
  }
};

template <>
struct Codec<const char*> {
  static void to_json(JsonWriter& w, const char* value) {
    w.string(value ? std::string_view(value) : std::string_view());
  }
};

template <>
struct Codec<char*> {
  static void to_json(JsonWriter& w, const char* value) {
    w.string(value ? std::string_view(value) : std::string_view());
  }
};

template <typename T>
struct Codec<std::optional<T>> {
  static Result<std::optional<T>> from_json(const JsonRef& v) {
    if (!v.valid() || v.is_null()) return std::optional<T>{};
    auto decoded = Codec<T>::from_json(v);
    if (!decoded) return unexpected(decoded.error());
    return std::optional<T>(std::move(*decoded));
  }
  static void to_json(JsonWriter& w, const std::optional<T>& value) {
    if (!value) {
      w.null();
    } else {
      Codec<T>::to_json(w, *value);
    }
  }
};

template <typename T>
struct Codec<std::vector<T>> {
  static Result<std::vector<T>> from_json(const JsonRef& v) {
    if (!v.is_array()) {
      return unexpected(Error::invalid_args(std::string("expected array, found ") + v.type_name()));
    }
    std::vector<T> out;
    out.reserve(v.size());
    for (JsonRef element : v.elements()) {
      auto item = Codec<T>::from_json(element);
      if (!item) return unexpected(item.error());
      out.push_back(std::move(*item));
    }
    return out;
  }
  static void to_json(JsonWriter& w, const std::vector<T>& value) {
    w.begin_array();
    for (const auto& item : value) Codec<T>::to_json(w, item);
    w.end_array();
  }
};

template <typename V>
struct Codec<std::map<std::string, V>> {
  static Result<std::map<std::string, V>> from_json(const JsonRef& v) {
    if (!v.is_object()) {
      return unexpected(
          Error::invalid_args(std::string("expected object, found ") + v.type_name()));
    }
    std::map<std::string, V> out;
    for (auto& [key, member] : v.members()) {
      auto item = Codec<V>::from_json(member);
      if (!item) return unexpected(item.error());
      out.emplace(std::string(key), std::move(*item));
    }
    return out;
  }
  static void to_json(JsonWriter& w, const std::map<std::string, V>& value) {
    w.begin_object();
    for (const auto& [key, item] : value) {
      w.key(key);
      Codec<V>::to_json(w, item);
    }
    w.end_object();
  }
};

template <typename V>
struct Codec<std::unordered_map<std::string, V>> {
  static Result<std::unordered_map<std::string, V>> from_json(const JsonRef& v) {
    if (!v.is_object()) {
      return unexpected(
          Error::invalid_args(std::string("expected object, found ") + v.type_name()));
    }
    std::unordered_map<std::string, V> out;
    for (auto& [key, member] : v.members()) {
      auto item = Codec<V>::from_json(member);
      if (!item) return unexpected(item.error());
      out.emplace(std::string(key), std::move(*item));
    }
    return out;
  }
  static void to_json(JsonWriter& w, const std::unordered_map<std::string, V>& value) {
    w.begin_object();
    for (const auto& [key, item] : value) {
      w.key(key);
      Codec<V>::to_json(w, item);
    }
    w.end_object();
  }
};

template <typename A, typename B>
struct Codec<std::pair<A, B>> {
  static Result<std::pair<A, B>> from_json(const JsonRef& v) {
    if (!v.is_array() || v.size() != 2) {
      return unexpected(Error::invalid_args("expected a 2-element array for pair"));
    }
    auto first = Codec<A>::from_json(v.at(0));
    if (!first) return unexpected(first.error());
    auto second = Codec<B>::from_json(v.at(1));
    if (!second) return unexpected(second.error());
    return std::pair<A, B>(std::move(*first), std::move(*second));
  }
  static void to_json(JsonWriter& w, const std::pair<A, B>& value) {
    w.begin_array();
    Codec<A>::to_json(w, value.first);
    Codec<B>::to_json(w, value.second);
    w.end_array();
  }
};

template <>
struct Codec<JsonRef> {
  static Result<JsonRef> from_json(const JsonRef& v) { return v; }
  static void to_json(JsonWriter& w, const JsonRef& v) {
    if (!v.valid()) {
      w.null();
      return;
    }
    w.push_value(yyjson_val_mut_copy(w.mut_doc(), v.raw()));
  }
};

/// Wraps a pre-serialized JSON string so it can be returned from a command
/// without being re-encoded.
class RawJson {
 public:
  explicit RawJson(std::string json) : json_(std::move(json)) {}
  [[nodiscard]] const std::string& str() const noexcept { return json_; }

 private:
  std::string json_;
};

template <>
struct Codec<Json> {
  static Result<Json> from_json(const JsonRef& v) { return Json::parse(to_json_string(v)); }
  static void to_json(JsonWriter& w, const Json& v) { w.raw_json(v.dump()); }
};

template <>
struct Codec<RawJson> {
  static Result<RawJson> from_json(const JsonRef& v) { return RawJson(to_json_string(v)); }
  static void to_json(JsonWriter& w, const RawJson& v) { w.raw_json(v.str()); }
};

/// Declares a `Codec` for a struct, the `#[derive(Serialize, Deserialize)]`
/// analog. Field names are the Rust-side JSON names:
///
///   struct Point { int x; int y; };
///   TAURI_JSON_CODEC(Point, (x, x), (y, y));
///
/// Must be invoked at global scope (or in a namespace enclosing the type).
#define TAURI_JSON_CODEC(Type, ...)                                                                \
  template <>                                                                                      \
  struct tauri::Codec<Type> {                                                                      \
    static ::tauri::Result<Type> from_json(const ::tauri::JsonRef& v) {                            \
      if (!v.is_object()) {                                                                        \
        return ::tauri::unexpected(                                                                \
            ::tauri::Error::invalid_args(std::string("expected object, found ") + v.type_name())); \
      }                                                                                            \
      Type out{};                                                                                  \
      TAURI_JSON_CODEC_FOR_EACH(TAURI_JSON_CODEC_FROM_ONE, __VA_ARGS__)                            \
      return out;                                                                                  \
    }                                                                                              \
    static void to_json(::tauri::JsonWriter& w, const Type& value) {                               \
      w.begin_object();                                                                            \
      TAURI_JSON_CODEC_FOR_EACH(TAURI_JSON_CODEC_TO_ONE, __VA_ARGS__)                              \
      w.end_object();                                                                              \
    }                                                                                              \
  };

#define TAURI_JSON_CODEC_FROM_ONE(pair) TAURI_JSON_CODEC_FROM_ONE_IMPL pair
#define TAURI_JSON_CODEC_FROM_ONE_IMPL(json_name, member)                         \
  {                                                                               \
    auto __decoded = ::tauri::from_json<decltype(out.member)>(v.get(#json_name)); \
    if (!__decoded) return ::tauri::unexpected(__decoded.error());                \
    out.member = std::move(*__decoded);                                           \
  }
#define TAURI_JSON_CODEC_TO_ONE(pair) TAURI_JSON_CODEC_TO_ONE_IMPL pair
#define TAURI_JSON_CODEC_TO_ONE_IMPL(json_name, member) \
  w.key(#json_name);                                    \
  ::tauri::to_json(w, value.member);

#define TAURI_JSON_CODEC_PP_NARG(...) \
  TAURI_JSON_CODEC_PP_NARG_(__VA_ARGS__, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define TAURI_JSON_CODEC_PP_NARG_(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, \
                                  _15, _16, N, ...)                                            \
  N

#define TAURI_JSON_CODEC_CAT_(a, b) a##b
#define TAURI_JSON_CODEC_CAT(a, b) TAURI_JSON_CODEC_CAT_(a, b)
#define TAURI_JSON_CODEC_FOR_EACH(macro, ...)                                          \
  TAURI_JSON_CODEC_CAT(TAURI_JSON_CODEC_APPLY_, TAURI_JSON_CODEC_PP_NARG(__VA_ARGS__)) \
  (macro, __VA_ARGS__)

#define TAURI_JSON_CODEC_APPLY_1(m, a1) m(a1)
#define TAURI_JSON_CODEC_APPLY_2(m, a1, a2) m(a1) m(a2)
#define TAURI_JSON_CODEC_APPLY_3(m, a1, a2, a3) m(a1) m(a2) m(a3)
#define TAURI_JSON_CODEC_APPLY_4(m, a1, a2, a3, a4) m(a1) m(a2) m(a3) m(a4)
#define TAURI_JSON_CODEC_APPLY_5(m, a1, a2, a3, a4, a5) m(a1) m(a2) m(a3) m(a4) m(a5)
#define TAURI_JSON_CODEC_APPLY_6(m, a1, a2, a3, a4, a5, a6) m(a1) m(a2) m(a3) m(a4) m(a5) m(a6)
#define TAURI_JSON_CODEC_APPLY_7(m, a1, a2, a3, a4, a5, a6, a7) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7)
#define TAURI_JSON_CODEC_APPLY_8(m, a1, a2, a3, a4, a5, a6, a7, a8) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8)
#define TAURI_JSON_CODEC_APPLY_9(m, a1, a2, a3, a4, a5, a6, a7, a8, a9) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9)
#define TAURI_JSON_CODEC_APPLY_10(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10)
#define TAURI_JSON_CODEC_APPLY_11(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11)
#define TAURI_JSON_CODEC_APPLY_12(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12)
#define TAURI_JSON_CODEC_APPLY_13(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13)
#define TAURI_JSON_CODEC_APPLY_14(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14) \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13) m(a14)
#define TAURI_JSON_CODEC_APPLY_15(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, \
                                  a15)                                                            \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13) m(a14) m(a15)
#define TAURI_JSON_CODEC_APPLY_16(m, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, \
                                  a15, a16)                                                       \
  m(a1) m(a2) m(a3) m(a4) m(a5) m(a6) m(a7) m(a8) m(a9) m(a10) m(a11) m(a12) m(a13) m(a14) m(a15) \
      m(a16)

// Convenience accessors used by the config loader.
inline std::string json_string_or(const JsonRef& object, std::string_view key,
                                  std::string default_value = {}) {
  if (auto v = object.get(key); v.is_string()) return std::string(v.str());
  return default_value;
}

inline bool json_bool_or(const JsonRef& object, std::string_view key, bool default_value) {
  if (auto v = object.get(key); v.is_bool()) return v.as_bool();
  return default_value;
}

inline std::int64_t json_int_or(const JsonRef& object, std::string_view key,
                                std::int64_t default_value) {
  auto v = object.get(key);
  if (!v.is_number()) return default_value;
  try {
    return v.as_i64();
  } catch (const Error&) {
    return default_value;
  }
}

inline double json_double_or(const JsonRef& object, std::string_view key, double default_value) {
  if (auto v = object.get(key); v.is_number()) return v.as_f64();
  return default_value;
}

}  // namespace tauri
