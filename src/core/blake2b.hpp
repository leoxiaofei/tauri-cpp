// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// BLAKE2b-512 (RFC 7693), used by minisign's prehashed signatures.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace tauri::detail {

class Blake2b {
 public:
  Blake2b();

  void update(const void* data, std::size_t size);
  void update(std::string_view data);
  /// Writes the 64-byte digest to `out` (must be 64 bytes wide).
  void final(std::uint8_t* out);

 private:
  void compress(const std::uint8_t* block, bool last);

  std::uint64_t h_[8];
  std::uint64_t t_[2];
  std::uint8_t buffer_[128];
  std::size_t buffer_size_;
};

/// Convenience wrapper: BLAKE2b-512 of `data` as 64 raw bytes.
std::string blake2b_512(std::string_view data);

}  // namespace tauri::detail
