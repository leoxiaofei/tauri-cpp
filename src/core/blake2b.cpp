// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// BLAKE2b-512 (RFC 7693).

#include "blake2b.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace tauri::detail {
namespace {

constexpr std::uint64_t kIv[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
};

constexpr std::uint8_t kSigma[12][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4},
    {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13},
    {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11},
    {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5},
    {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
    {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
};

inline std::uint64_t rotr64(std::uint64_t value, int count) {
  return (value >> count) | (value << (64 - count));
}

inline void g(std::uint64_t& a, std::uint64_t& b, std::uint64_t& c, std::uint64_t& d,
              std::uint64_t x, std::uint64_t y) {
  a = a + b + x;
  d = rotr64(d ^ a, 32);
  c = c + d;
  b = rotr64(b ^ c, 24);
  a = a + b + y;
  d = rotr64(d ^ a, 16);
  c = c + d;
  b = rotr64(b ^ c, 63);
}

std::uint64_t load64(const std::uint8_t* data) {
  std::uint64_t value = 0;
  for (int index = 0; index < 8; ++index) {
    value |= static_cast<std::uint64_t>(data[index]) << (8 * index);
  }
  return value;
}

void store64(std::uint8_t* out, std::uint64_t value) {
  for (int index = 0; index < 8; ++index) {
    out[index] = static_cast<std::uint8_t>((value >> (8 * index)) & 0xFF);
  }
}

}  // namespace

Blake2b::Blake2b() : t_{0, 0}, buffer_size_(0) {
  std::memcpy(h_, kIv, sizeof(h_));
  // Parameter block: digest length 64, key length 0, fanout 1, depth 1.
  h_[0] ^= 0x01010000ULL ^ 64ULL;
}

void Blake2b::compress(const std::uint8_t* block, bool last) {
  std::uint64_t m[16];
  std::uint64_t v[16];
  for (int index = 0; index < 16; ++index) m[index] = load64(block + index * 8);
  for (int index = 0; index < 8; ++index) {
    v[index] = h_[index];
    v[index + 8] = kIv[index];
  }
  v[12] ^= t_[0];
  v[13] ^= t_[1];
  if (last) v[14] = ~v[14];

  for (int round = 0; round < 12; ++round) {
    const std::uint8_t* sigma = kSigma[round];
    g(v[0], v[4], v[8], v[12], m[sigma[0]], m[sigma[1]]);
    g(v[1], v[5], v[9], v[13], m[sigma[2]], m[sigma[3]]);
    g(v[2], v[6], v[10], v[14], m[sigma[4]], m[sigma[5]]);
    g(v[3], v[7], v[11], v[15], m[sigma[6]], m[sigma[7]]);
    g(v[0], v[5], v[10], v[15], m[sigma[8]], m[sigma[9]]);
    g(v[1], v[6], v[11], v[12], m[sigma[10]], m[sigma[11]]);
    g(v[2], v[7], v[8], v[13], m[sigma[12]], m[sigma[13]]);
    g(v[3], v[4], v[9], v[14], m[sigma[14]], m[sigma[15]]);
  }

  for (int index = 0; index < 8; ++index) h_[index] ^= v[index] ^ v[index + 8];
}

void Blake2b::update(const void* data, std::size_t size) {
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  while (size > 0) {
    if (buffer_size_ == 128) {
      t_[0] += 128;
      if (t_[0] < 128) ++t_[1];
      compress(buffer_, false);
      buffer_size_ = 0;
    }
    const std::size_t take = std::min<std::size_t>(size, 128 - buffer_size_);
    std::memcpy(buffer_ + buffer_size_, bytes, take);
    buffer_size_ += take;
    bytes += take;
    size -= take;
  }
}

void Blake2b::update(std::string_view data) { update(data.data(), data.size()); }

void Blake2b::final(std::uint8_t* out) {
  t_[0] += buffer_size_;
  if (t_[0] < buffer_size_) ++t_[1];
  std::memset(buffer_ + buffer_size_, 0, 128 - buffer_size_);
  compress(buffer_, true);
  for (int index = 0; index < 8; ++index) store64(out + index * 8, h_[index]);
}

std::string blake2b_512(std::string_view data) {
  Blake2b hasher;
  hasher.update(data);
  std::string digest(64, '\0');
  hasher.final(reinterpret_cast<std::uint8_t*>(digest.data()));
  return digest;
}

}  // namespace tauri::detail
