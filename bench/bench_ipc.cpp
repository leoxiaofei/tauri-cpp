// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// C++ half of the throughput comparison against `bench/rust_baseline`.
// The workloads mirror the Rust program one to one:
//
//   json_decode      parse a fixed payload, read four fields
//   json_encode      build and serialize a fixed response object
//   command_dispatch parse an IPC envelope, decode typed arguments, run the
//                    command, serialize the response envelope
//
// Build with -DTAURI_BUILD_BENCHMARKS=ON and run `tauri_bench`.

#include <tauri/tauri.hpp>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char* kPayload =
    R"({"name":"Tauri","count":42,"ratio":0.75,"tags":["a","b","c"],"nested":{"x":1,"y":2},"active":true})";

constexpr const char* kEnvelope =
    R"({"cmd":"bench_command","callbackId":1,"errorId":2,"payload":{"name":"Tauri","count":42,"ratio":0.75,"active":true}})";

struct Measurement {
  std::string name;
  std::uint64_t iterations = 0;
  std::uint64_t total_ns = 0;
  double ns_per_op = 0.0;
  std::uint64_t checksum = 0;
};

std::uint64_t now_ns() {
  using clock = std::chrono::steady_clock;
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now().time_since_epoch())
          .count());
}

std::string wide_to_utf8(const wchar_t* text) {
  if (text == nullptr) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (size <= 1) return {};
  std::string out(static_cast<std::size_t>(size - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
  return out;
}

std::string registry_string(HKEY root, const wchar_t* subkey, const wchar_t* name) {
  wchar_t buffer[512]{};
  DWORD bytes = sizeof(buffer);
  HKEY key = nullptr;
  std::string value;
  if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &key) == ERROR_SUCCESS) {
    if (RegQueryValueExW(key, name, nullptr, nullptr, reinterpret_cast<LPBYTE>(buffer), &bytes) ==
        ERROR_SUCCESS) {
      value = wide_to_utf8(buffer);
    }
    RegCloseKey(key);
  }
  return value;
}

std::string cpu_name() {
  return registry_string(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                         L"ProcessorNameString");
}

std::string os_version() {
  const std::string name = registry_string(
      HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName");
  const std::string build = registry_string(
      HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuild");
  return name + " (build " + build + ")";
}

std::string utc_timestamp() {
  std::time_t now = std::time(nullptr);
  std::tm utc{};
  gmtime_s(&utc, &now);
  std::ostringstream out;
  out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
  return out.str();
}

template <typename Fn>
Measurement measure(std::string name, std::uint64_t iterations, std::uint64_t warmup, Fn&& fn) {
  for (std::uint64_t i = 0; i < warmup; ++i) fn();
  const std::uint64_t start = now_ns();
  std::uint64_t checksum = 0;
  for (std::uint64_t i = 0; i < iterations; ++i) checksum += fn();
  const std::uint64_t total = now_ns() - start;

  Measurement measurement;
  measurement.name = std::move(name);
  measurement.iterations = iterations;
  measurement.total_ns = total;
  measurement.ns_per_op = static_cast<double>(total) / static_cast<double>(iterations);
  measurement.checksum = checksum;
  return measurement;
}

// ---- workloads ------------------------------------------------------------

std::uint64_t json_decode_once() {
  auto document = tauri::Json::parse(kPayload);
  const tauri::JsonRef root = document->ref();
  const std::size_t name_len = root.get("name").str().size();
  const std::uint64_t count = root.get("count").as_u64();
  const double ratio = root.get("ratio").as_f64();
  const std::size_t tags = root.get("tags").size();
  const std::uint64_t nested = root.get("nested").get("x").as_u64();
  const bool active = root.get("active").as_bool();
  return name_len + count + static_cast<std::uint64_t>(ratio * 100) + tags + nested +
         (active ? 1 : 0);
}

std::uint64_t json_encode_once() {
  tauri::JsonWriter writer;
  writer.begin_object();
  writer.key("message").string("Hello, Tauri!");
  writer.key("count").integer(42);
  writer.key("ok").boolean(true);
  writer.key("values").begin_array().integer(1).integer(2).integer(3).integer(4).integer(5);
  writer.end_array();
  writer.end_object();
  return writer.dump().size();
}

}  // namespace

TAURI_COMMAND(bench_command, (std::string, name), (std::uint64_t, count), (double, ratio),
              (bool, active)) {
  tauri::JsonWriter writer;
  writer.begin_object();
  writer.key("message").string("Hello, " + name + "!");
  writer.key("ratio").real(ratio);
  writer.key("active").boolean(active);
  writer.end_object();
  return tauri::RawJson(writer.dump());
}

int main(int argc, char** argv) {
  std::string output_path = "bench-results/tauri_bench.json";
  for (int i = 1; i < argc; ++i) {
    const std::string argument(argv[i]);
    if (argument.rfind("--out=", 0) == 0) output_path = argument.substr(6);
  }

  tauri::CommandRegistry registry = tauri::generate_handler<bench_command>();
  tauri::CommandContext context;
  tauri::StateManager state;
  context.state = &state;

  constexpr std::uint64_t kDecodeIterations = 1'000'000;
  constexpr std::uint64_t kEncodeIterations = 1'000'000;
  constexpr std::uint64_t kDispatchIterations = 500'000;
  constexpr std::uint64_t kWarmup = 50'000;

  std::vector<Measurement> results;
  results.push_back(
      measure("json_decode", kDecodeIterations, kWarmup, [] { return json_decode_once(); }));
  results.push_back(
      measure("json_encode", kEncodeIterations, kWarmup, [] { return json_encode_once(); }));

  std::uint64_t dispatch_checksum = 0;
  {
    const std::uint64_t iterations = kDispatchIterations;
    for (std::uint64_t i = 0; i < kWarmup; ++i) {
      auto document = tauri::Json::parse(kEnvelope);
      tauri::ResponseSender sender(
          [&](tauri::Response response) { dispatch_checksum += response.body.size(); });
      registry.invoke("bench_command", context, document->ref().get("payload"), sender);
    }
    const std::uint64_t start = now_ns();
    for (std::uint64_t i = 0; i < iterations; ++i) {
      auto document = tauri::Json::parse(kEnvelope);
      tauri::ResponseSender sender(
          [&](tauri::Response response) { dispatch_checksum += response.body.size(); });
      registry.invoke("bench_command", context, document->ref().get("payload"), sender);
    }
    const std::uint64_t total = now_ns() - start;
    Measurement measurement;
    measurement.name = "command_dispatch";
    measurement.iterations = iterations;
    measurement.total_ns = total;
    measurement.ns_per_op = static_cast<double>(total) / static_cast<double>(iterations);
    measurement.checksum = dispatch_checksum;
    results.push_back(measurement);
  }

  for (const auto& result : results) {
    std::cout << result.name << " iterations=" << result.iterations
              << " total_ns=" << result.total_ns << " ns_per_op=" << std::fixed
              << std::setprecision(3) << result.ns_per_op << " checksum=" << result.checksum
              << '\n';
  }

  std::ostringstream json;
  json << "{\n  \"toolchain\": \"MSVC " << _MSC_VER << "\",\n";
  json << "  \"cpu\": \"" << cpu_name() << "\",\n";
  json << "  \"os\": \"" << os_version() << "\",\n";
  json << "  \"timestamp_utc\": \"" << utc_timestamp() << "\",\n";
  json << "  \"benchmarks\": [\n";
  for (std::size_t index = 0; index < results.size(); ++index) {
    const auto& result = results[index];
    json << "    {\"name\": \"" << result.name << "\", \"iterations\": " << result.iterations
         << ", \"total_ns\": " << result.total_ns << ", \"ns_per_op\": " << std::fixed
         << std::setprecision(3) << result.ns_per_op << ", \"checksum\": " << result.checksum
         << "}";
    json << (index + 1 < results.size() ? ",\n" : "\n");
  }
  json << "  ]\n}\n";

  std::cout << "BEGIN_RESULTS_JSON\n" << json.str() << "END_RESULTS_JSON\n";

  if (!output_path.empty()) {
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(output_path).parent_path(), error);
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (output) output << json.str();
  }
  return 0;
}
