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

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/utsname.h>
#else
#include <sys/utsname.h>
#endif

#include <algorithm>
#include <cctype>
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
#include <string_view>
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

#if defined(_WIN32)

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

#elif defined(__APPLE__)

std::string sysctl_string(const char* name) {
  char buffer[512]{};
  std::size_t size = sizeof(buffer);
  if (sysctlbyname(name, buffer, &size, nullptr, 0) != 0) return {};
  return std::string(buffer, size > 0 ? size - 1 : 0);
}

std::string cpu_name() {
  std::string brand = sysctl_string("machdep.cpu.brand_string");
  if (brand.empty()) brand = sysctl_string("hw.model");
  return brand;
}

std::string os_version() {
  std::string product = sysctl_string("kern.osproductversion");
  struct utsname info {};
  const std::string release = uname(&info) == 0 ? info.release : "";
  if (product.empty()) product = release;
  return "macOS " + product + " (Darwin " + release + ")";
}

#else

std::string trim_copy(std::string text) {
  const auto not_space = [](unsigned char character) { return !std::isspace(character); };
  text.erase(text.begin(), std::find_if(text.begin(), text.end(), not_space));
  text.erase(std::find_if(text.rbegin(), text.rend(), not_space).base(), text.end());
  return text;
}

std::string cpu_name() {
  std::ifstream cpuinfo("/proc/cpuinfo");
  std::string line;
  while (std::getline(cpuinfo, line)) {
    if (line.rfind("model name", 0) != 0 && line.rfind("Model", 0) != 0) continue;
    const std::size_t colon = line.find(':');
    if (colon != std::string::npos) return trim_copy(line.substr(colon + 1));
  }
  struct utsname info {};
  if (uname(&info) == 0) return info.machine;
  return "unknown";
}

std::string os_version() {
  std::ifstream release("/etc/os-release");
  std::string line;
  while (std::getline(release, line)) {
    if (line.rfind("PRETTY_NAME=", 0) != 0) continue;
    std::string value = line.substr(12);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
      value = value.substr(1, value.size() - 2);
    }
    return value;
  }
  struct utsname info {};
  if (uname(&info) == 0) return std::string(info.sysname) + " " + info.release;
  return "unknown";
}

#endif

std::string toolchain_name() {
#if defined(_MSC_VER)
  return "MSVC " + std::to_string(_MSC_VER);
#elif defined(__clang__)
  return std::string("Clang ") + __clang_version__;
#elif defined(__GNUC__)
  return "GCC " + std::to_string(__GNUC__) + "." + std::to_string(__GNUC_MINOR__) + "." +
         std::to_string(__GNUC_PATCHLEVEL__);
#else
  return "unknown";
#endif
}

std::string escape_json(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (char character : text) {
    switch (character) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default: out.push_back(character); break;
    }
  }
  return out;
}

std::string utc_timestamp() {
  std::time_t now = std::time(nullptr);
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &now);
#else
  gmtime_r(&now, &utc);
#endif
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
  (void)count;  // Only the decode cost is benchmarked; the value is not echoed.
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
  json << "{\n  \"toolchain\": \"" << escape_json(toolchain_name()) << "\",\n";
  json << "  \"cpu\": \"" << escape_json(cpu_name()) << "\",\n";
  json << "  \"os\": \"" << escape_json(os_version()) << "\",\n";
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
    const std::filesystem::path parent = std::filesystem::path(output_path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, error);
    std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
    if (output) output << json.str();
  }
  return 0;
}
