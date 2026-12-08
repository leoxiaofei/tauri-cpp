// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "core/blake2b.hpp"
#include "core/minisign.hpp"
#include "tauri/updater.hpp"

namespace {

std::string read_text(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  REQUIRE(input.good());
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

std::filesystem::path fixture(const char* name) {
  return std::filesystem::path(TAURI_TEST_DATA_DIR) / "updater" / name;
}

std::string to_hex(std::string_view bytes) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (unsigned char character : bytes) {
    out.push_back(kHex[character >> 4]);
    out.push_back(kHex[character & 0x0F]);
  }
  return out;
}

}  // namespace

TEST_CASE("blake2b-512 matches the RFC test vectors") {
  CHECK(to_hex(tauri::detail::blake2b_512("")) ==
        "786a02f742015903c6c6fd852552d272912f4740e15847618a86e217f71f5419"
        "d25e1031afee585313896444934eb04b903a685b1448b755d56f701afe9be2ce");
  CHECK(to_hex(tauri::detail::blake2b_512("abc")) ==
        "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
        "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");
}

TEST_CASE("base64 decoding") {
  auto decoded = tauri::detail::base64_decode("aGVsbG8=");
  REQUIRE(decoded.has_value());
  CHECK(*decoded == "hello");
  CHECK_FALSE(tauri::detail::base64_decode("a").has_value());
  CHECK_FALSE(tauri::detail::base64_decode("!!!!").has_value());
}

TEST_CASE("minisign verifies a real minisign signature") {
  const std::string payload = read_text(fixture("payload.bin"));
  const std::string signature = read_text(fixture("payload.minisig"));
  const std::string public_key = read_text(fixture("pub.key"));

  auto result = tauri::detail::verify_minisign(payload, signature, public_key);
  REQUIRE(result.has_value());

  std::string tampered = payload;
  tampered[0] = static_cast<char>(tampered[0] == 't' ? 'T' : 't');
  CHECK_FALSE(tauri::detail::verify_minisign(tampered, signature, public_key).has_value());
}

TEST_CASE("minisign rejects a mismatched key and malformed files") {
  const std::string payload = read_text(fixture("payload.bin"));
  const std::string signature = read_text(fixture("payload.minisig"));
  CHECK_FALSE(tauri::detail::verify_minisign(payload, signature, "not-a-key").has_value());
  CHECK_FALSE(tauri::detail::verify_minisign(payload, "garbage", read_text(fixture("pub.key")))
                  .has_value());
}

namespace {

std::string file_url(const std::filesystem::path& path) {
  const std::string generic = path.generic_string();
#if defined(_WIN32)
  return "file:///" + generic;
#else
  return "file://" + generic;
#endif
}

std::string path_string(const std::filesystem::path& path) { return path.generic_string(); }

}  // namespace

TEST_CASE("version comparison") {
  CHECK(tauri::compare_versions("1.2.0", "1.2.0") == 0);
  CHECK(tauri::compare_versions("1.2.0", "1.10.0") < 0);
  CHECK(tauri::compare_versions("2.0", "1.9.9") > 0);
  CHECK(tauri::compare_versions("1.0.0", "1.0") == 0);
  CHECK(tauri::compare_versions("1.0.0-beta", "1.0.0") < 0);
  CHECK(tauri::compare_versions("1.0.0-alpha", "1.0.0-beta") < 0);
}

TEST_CASE("updater configuration parses plugins.updater") {
  auto document = tauri::Json::parse(R"({
    "endpoints": ["https://example.com/{{target}}/{{current_version}}"],
    "pubkey": "RWQ4wGHx5NCQMNhodwDqz4U3qjz9UtCWPf2RZP5EUtK3I+vkJm+VOEpA",
    "target": "custom-target"
  })");
  REQUIRE(document.has_value());
  auto config = tauri::UpdaterConfig::from_json(document->ref(), "1.2.3");
  REQUIRE(config.has_value());
  CHECK(config->endpoints.size() == 1);
  CHECK(config->current_version == "1.2.3");
  CHECK(config->target == "custom-target");
  CHECK_FALSE(config->disabled);
}

TEST_CASE("updater checks a file manifest and verifies the download") {
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "tauri-cpp-updater-test";
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory);

  const std::string payload = read_text(fixture("payload.bin"));
  const std::string signature = read_text(fixture("payload.minisig"));
  const std::string public_key = read_text(fixture("pub.key"));

  const auto artifact = directory / "update.bin";
  std::filesystem::copy_file(fixture("payload.bin"), artifact,
                             std::filesystem::copy_options::overwrite_existing);

  tauri::JsonWriter manifest;
  manifest.begin_object();
  manifest.key("version").string("9.9.9");
  manifest.key("notes").string("test release");
  manifest.key("pub_date").string("2026-01-01T00:00:00Z");
  manifest.key("platforms").begin_object();
  manifest.key("test-target").begin_object();
  manifest.key("signature").string(signature);
  manifest.key("url").string(file_url(artifact));
  manifest.end_object();
  manifest.end_object();
  manifest.end_object();

  const auto manifest_path = directory / "latest.json";
  std::ofstream(manifest_path, std::ios::binary) << manifest.dump();

  tauri::UpdaterConfig config;
  config.endpoints = {file_url(manifest_path)};
  config.pubkey = public_key;
  config.current_version = "0.1.0";
  config.target = "test-target";

  tauri::Updater updater(config);
  auto update = updater.check();
  REQUIRE(update.has_value());
  REQUIRE(update->has_value());
  CHECK((*update)->version == "9.9.9");
  CHECK((*update)->notes == "test release");

  const auto downloads = directory / "downloads";
  auto package = updater.download_and_verify(**update, downloads);
  REQUIRE(package.has_value());
  CHECK(read_text(*package) == payload);

  config.current_version = "9.9.9";
  tauri::Updater current(config);
  auto none = current.check();
  REQUIRE(none.has_value());
  CHECK_FALSE(none->has_value());

  std::filesystem::remove_all(directory);
}

TEST_CASE("updater rejects a tampered signature") {
  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / "tauri-cpp-updater-tamper";
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory);

  const std::string signature = read_text(fixture("payload.minisig"));
  const std::string public_key = read_text(fixture("pub.key"));

  const auto artifact = directory / "update.bin";
  std::filesystem::copy_file(fixture("payload.bin"), artifact,
                             std::filesystem::copy_options::overwrite_existing);

  tauri::JsonWriter manifest;
  manifest.begin_object();
  manifest.key("version").string("9.9.9");
  manifest.key("platforms").begin_object();
  manifest.key("test-target").begin_object();
  std::string tampered = signature;
  const auto position = tampered.find("RUQ");
  REQUIRE(position != std::string::npos);
  tampered[position + 10] = tampered[position + 10] == 'A' ? 'B' : 'A';
  manifest.key("signature").string(tampered);
  manifest.key("url").string(file_url(artifact));
  manifest.end_object();
  manifest.end_object();
  manifest.end_object();

  const auto manifest_path = directory / "latest.json";
  std::ofstream(manifest_path, std::ios::binary) << manifest.dump();

  tauri::UpdaterConfig config;
  config.endpoints = {file_url(manifest_path)};
  config.pubkey = public_key;
  config.current_version = "0.1.0";
  config.target = "test-target";

  tauri::Updater updater(config);
  auto update = updater.check();
  REQUIRE(update.has_value());
  REQUIRE(update->has_value());
  auto package = updater.download_and_verify(**update, directory / "downloads");
  CHECK_FALSE(package.has_value());

  std::filesystem::remove_all(directory);
}
