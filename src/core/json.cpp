// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include "tauri/json.hpp"

#include <cstdlib>
#include <cstring>
#include <utility>

namespace tauri {
namespace {

std::string format_parse_error(const yyjson_read_err& err) {
  if (err.msg == nullptr) {
    return "failed to parse JSON";
  }
  std::string message = "failed to parse JSON at byte ";
  message += std::to_string(err.pos);
  message += ": ";
  message += err.msg;
  return message;
}

char* write_document(const yyjson_doc* doc, yyjson_write_flag flags, std::size_t* len) {
  return yyjson_write_opts(doc, flags, nullptr, len, nullptr);
}

char* write_mutable_document(const yyjson_mut_doc* doc, yyjson_write_flag flags, std::size_t* len) {
  return yyjson_mut_write_opts(doc, flags, nullptr, len, nullptr);
}

}  // namespace

Json::Document::~Document() {
  if (doc != nullptr) {
    yyjson_doc_free(doc);
  }
}

Result<Json> Json::parse(std::string_view text) {
  if (text.empty()) {
    return unexpected(Error::json("failed to parse JSON: empty input"));
  }

  yyjson_read_err err{};
  yyjson_doc* doc = yyjson_read_opts(const_cast<char*>(text.data()), text.size(),
                                     YYJSON_READ_NOFLAG, nullptr, &err);
  if (doc == nullptr) {
    return unexpected(Error::json(format_parse_error(err)));
  }

  auto document = std::make_shared<Document>();
  document->doc = doc;
  return Json(std::move(document));
}

std::string Json::dump() const {
  if (!doc_ || doc_->doc == nullptr) {
    return "null";
  }
  std::size_t len = 0;
  char* text = write_document(doc_->doc, YYJSON_WRITE_NOFLAG, &len);
  if (text == nullptr) {
    throw Error::json("failed to serialize JSON");
  }
  std::string out(text, len);
  free(text);
  return out;
}

std::string Json::dump_pretty() const {
  if (!doc_ || doc_->doc == nullptr) {
    return "null";
  }
  std::size_t len = 0;
  char* text = write_document(doc_->doc, YYJSON_WRITE_PRETTY, &len);
  if (text == nullptr) {
    throw Error::json("failed to serialize JSON");
  }
  std::string out(text, len);
  free(text);
  return out;
}

JsonWriter::JsonWriter() : doc_(yyjson_mut_doc_new(nullptr)), root_(nullptr) {
  if (doc_ == nullptr) {
    throw Error::json("failed to allocate JSON writer");
  }
}

JsonWriter::~JsonWriter() {
  if (doc_ != nullptr) {
    yyjson_mut_doc_free(doc_);
  }
}

JsonWriter::JsonWriter(JsonWriter&& other) noexcept
    : doc_(other.doc_),
      root_(other.root_),
      stack_(std::move(other.stack_)),
      pending_key_(std::move(other.pending_key_)),
      has_pending_key_(other.has_pending_key_) {
  other.doc_ = nullptr;
  other.root_ = nullptr;
  other.has_pending_key_ = false;
}

JsonWriter& JsonWriter::operator=(JsonWriter&& other) noexcept {
  if (this != &other) {
    if (doc_ != nullptr) {
      yyjson_mut_doc_free(doc_);
    }
    doc_ = other.doc_;
    root_ = other.root_;
    stack_ = std::move(other.stack_);
    pending_key_ = std::move(other.pending_key_);
    has_pending_key_ = other.has_pending_key_;
    other.doc_ = nullptr;
    other.root_ = nullptr;
    other.has_pending_key_ = false;
  }
  return *this;
}

yyjson_mut_val* JsonWriter::current_container() const noexcept {
  return stack_.empty() ? nullptr : stack_.back();
}

void JsonWriter::push_value(yyjson_mut_val* value) {
  if (value == nullptr) {
    throw Error::json("failed to allocate JSON value");
  }
  if (stack_.empty()) {
    if (root_ != nullptr) {
      throw Error::json("JSON writer already has a root value");
    }
    root_ = value;
    yyjson_mut_doc_set_root(doc_, value);
    return;
  }

  yyjson_mut_val* container = stack_.back();
  if (yyjson_mut_is_arr(container)) {
    if (!yyjson_mut_arr_append(container, value)) {
      throw Error::json("failed to append JSON array element");
    }
    return;
  }

  if (!has_pending_key_) {
    throw Error::json("missing key before JSON object value");
  }
  yyjson_mut_val* key = yyjson_mut_strncpy(doc_, pending_key_.data(), pending_key_.size());
  if (key == nullptr || !yyjson_mut_obj_put(container, key, value)) {
    throw Error::json("failed to insert JSON object member");
  }
  has_pending_key_ = false;
}

JsonWriter& JsonWriter::begin_object() {
  yyjson_mut_val* object = yyjson_mut_obj(doc_);
  push_value(object);
  stack_.push_back(object);
  return *this;
}

JsonWriter& JsonWriter::end_object() {
  if (stack_.empty() || !yyjson_mut_is_obj(stack_.back())) {
    throw Error::json("unbalanced JSON object");
  }
  if (has_pending_key_) {
    throw Error::json("missing value after JSON object key");
  }
  stack_.pop_back();
  return *this;
}

JsonWriter& JsonWriter::begin_array() {
  yyjson_mut_val* array = yyjson_mut_arr(doc_);
  push_value(array);
  stack_.push_back(array);
  return *this;
}

JsonWriter& JsonWriter::end_array() {
  if (stack_.empty() || !yyjson_mut_is_arr(stack_.back())) {
    throw Error::json("unbalanced JSON array");
  }
  stack_.pop_back();
  return *this;
}

JsonWriter& JsonWriter::key(std::string_view name) {
  if (stack_.empty() || !yyjson_mut_is_obj(stack_.back())) {
    throw Error::json("JSON object key outside object");
  }
  if (has_pending_key_) {
    throw Error::json("duplicate JSON object key");
  }
  pending_key_.assign(name.data(), name.size());
  has_pending_key_ = true;
  return *this;
}

JsonWriter& JsonWriter::null() {
  push_value(yyjson_mut_null(doc_));
  return *this;
}

JsonWriter& JsonWriter::boolean(bool value) {
  push_value(yyjson_mut_bool(doc_, value));
  return *this;
}

JsonWriter& JsonWriter::integer(std::int64_t value) {
  push_value(yyjson_mut_sint(doc_, value));
  return *this;
}

JsonWriter& JsonWriter::uinteger(std::uint64_t value) {
  push_value(yyjson_mut_uint(doc_, value));
  return *this;
}

JsonWriter& JsonWriter::real(double value) {
  push_value(yyjson_mut_real(doc_, value));
  return *this;
}

JsonWriter& JsonWriter::string(std::string_view value) {
  push_value(yyjson_mut_strncpy(doc_, value.data(), value.size()));
  return *this;
}

JsonWriter& JsonWriter::raw_json(std::string_view json) {
  push_value(yyjson_mut_rawncpy(doc_, json.data(), json.size()));
  return *this;
}

std::string JsonWriter::dump() const {
  if (root_ == nullptr) {
    return "null";
  }
  std::size_t len = 0;
  char* text = write_mutable_document(doc_, YYJSON_WRITE_NOFLAG, &len);
  if (text == nullptr) {
    throw Error::json("failed to serialize JSON");
  }
  std::string out(text, len);
  free(text);
  return out;
}

}  // namespace tauri
