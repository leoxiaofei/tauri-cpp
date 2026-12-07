// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "tauri/json.hpp"

using tauri::Codec;
using tauri::Error;
using tauri::Json;
using tauri::JsonRef;
using tauri::JsonWriter;

namespace {

struct Point {
  int x = 0;
  int y = 0;
};

}  // namespace

TAURI_JSON_CODEC(Point, (x, x), (y, y));

TEST_CASE("parse scalars") {
  auto doc = Json::parse(R"({"a":1,"b":true,"c":null,"d":"hello","e":1.5})");
  REQUIRE(doc.has_value());
  const JsonRef root = doc->ref();
  CHECK(root.is_object());
  CHECK(root.get("a").as_i64() == 1);
  CHECK(root.get("b").as_bool() == true);
  CHECK(root.get("c").is_null());
  CHECK(root.get("d").str() == "hello");
  CHECK(root.get("e").as_f64() == doctest::Approx(1.5));
  CHECK(root.get("missing").valid() == false);
  CHECK(root.size() == 5);
}

TEST_CASE("parse invalid json reports position") {
  auto doc = Json::parse(R"({"a":})");
  REQUIRE_FALSE(doc.has_value());
  CHECK(doc.error().kind() == tauri::ErrorKind::Json);
  CHECK(doc.error().message().find("failed to parse JSON") != std::string::npos);
}

TEST_CASE("escaped strings are unescaped") {
  auto doc = Json::parse(R"({"s":"line\nbreak \"quoted\" \u00e9"})");
  REQUIRE(doc.has_value());
  const auto value = doc->ref().get("s").str();
  CHECK(value == "line\nbreak \"quoted\" \xC3\xA9");
}

TEST_CASE("arrays and members") {
  auto doc = Json::parse(R"({"items":[1,2,3],"obj":{"k":"v"}})");
  REQUIRE(doc.has_value());
  const auto root = doc->ref();
  std::int64_t sum = 0;
  for (JsonRef item : root.get("items").elements()) sum += item.as_i64();
  CHECK(sum == 6);
  CHECK(root.get("items").size() == 3);

  auto members = root.get("obj").members();
  REQUIRE(members.size() == 1);
  CHECK(members[0].first == "k");
  CHECK(members[0].second.str() == "v");
}

TEST_CASE("writer round trip") {
  JsonWriter writer;
  writer.begin_object();
  writer.key("name").string("tauri");
  writer.key("version").integer(2);
  writer.key("enabled").boolean(true);
  writer.key("missing").null();
  writer.key("list").begin_array().integer(1).integer(2).end_array();
  writer.end_object();

  const std::string text = writer.dump();
  auto parsed = Json::parse(text);
  REQUIRE(parsed.has_value());
  CHECK(parsed->ref().get("name").str() == "tauri");
  CHECK(parsed->ref().get("version").as_i64() == 2);
  CHECK(parsed->ref().get("list").size() == 2);
}

TEST_CASE("codec for primitives and containers") {
  auto value = tauri::from_json_string<std::vector<int>>("[1,2,3]");
  REQUIRE(value.has_value());
  CHECK(*value == std::vector<int>{1, 2, 3});

  CHECK(tauri::to_json_string(42) == "42");
  CHECK(tauri::to_json_string(std::string("hi")) == "\"hi\"");
  CHECK(tauri::to_json_string(true) == "true");
  CHECK(tauri::to_json_string(std::optional<int>{}) == "null");

  auto nested =
      tauri::from_json_string<std::map<std::string, std::vector<int>>>(R"({"a":[1],"b":[]})");
  REQUIRE(nested.has_value());
  CHECK((*nested)["a"].size() == 1);
}

TEST_CASE("struct codec macro") {
  auto point = tauri::from_json_string<Point>(R"({"x":3,"y":4})");
  REQUIRE(point.has_value());
  CHECK(point->x == 3);
  CHECK(point->y == 4);
  CHECK(tauri::to_json_string(*point) == R"({"x":3,"y":4})");

  auto bad = tauri::from_json_string<Point>(R"({"x":"nope"})");
  REQUIRE_FALSE(bad.has_value());
  CHECK(bad.error().kind() == tauri::ErrorKind::InvalidArgs);
}

TEST_CASE("missing struct field fails") {
  auto point = tauri::from_json_string<Point>(R"({"x":1})");
  REQUIRE_FALSE(point.has_value());
  CHECK(point.error().message().find("expected integer") != std::string::npos);
}

TEST_CASE("writer rejects struct without key") {
  JsonWriter writer;
  writer.begin_object();
  CHECK_THROWS_AS(writer.integer(1), Error);
}
