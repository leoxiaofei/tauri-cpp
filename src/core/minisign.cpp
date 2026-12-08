// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// minisign (ed25519) signature verification.

#include "minisign.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <ed25519.h>

#include "blake2b.hpp"

namespace tauri::detail {
namespace {

std::vector<std::string> split_lines(std::string_view text) {
  std::vector<std::string> lines;
  std::string current;
  for (char character : text) {
    if (character == '\n') {
      if (!current.empty() && current.back() == '\r') current.pop_back();
      lines.push_back(current);
      current.clear();
    } else {
      current.push_back(character);
    }
  }
  if (!current.empty()) {
    if (current.back() == '\r') current.pop_back();
    lines.push_back(current);
  }
  return lines;
}

std::string trim(std::string_view text) {
  const auto not_space = [](unsigned char character) { return !std::isspace(character); };
  auto begin = std::find_if(text.begin(), text.end(), not_space);
  auto end = std::find_if(text.rbegin(), text.rend(), not_space).base();
  if (begin >= end) return {};
  return std::string(begin, end);
}

bool is_comment(const std::string& line) {
  return line.rfind("untrusted comment:", 0) == 0 || line.rfind("trusted comment:", 0) == 0;
}

Result<std::string> decode_minisign_base64(std::string_view line) {
  return base64_decode(trim(line));
}

}  // namespace

Result<std::string> base64_decode(std::string_view text) {
  std::string cleaned;
  cleaned.reserve(text.size());
  for (char character : text) {
    if (character == '=') {
      cleaned.push_back(character);
    } else if ((character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
               (character >= '0' && character <= '9') || character == '+' || character == '/') {
      cleaned.push_back(character);
    } else if (std::isspace(static_cast<unsigned char>(character))) {
      continue;
    } else {
      return unexpected(Error::invalid_args("invalid base64 character"));
    }
  }
  if (cleaned.size() % 4 != 0) {
    return unexpected(Error::invalid_args("invalid base64 length"));
  }
  auto value_of = [](char character) -> int {
    if (character >= 'A' && character <= 'Z') return character - 'A';
    if (character >= 'a' && character <= 'z') return character - 'a' + 26;
    if (character >= '0' && character <= '9') return character - '0' + 52;
    if (character == '+') return 62;
    if (character == '/') return 63;
    return -1;
  };
  std::string output;
  output.reserve(cleaned.size() / 4 * 3);
  for (std::size_t index = 0; index < cleaned.size(); index += 4) {
    const int a = value_of(cleaned[index]);
    const int b = value_of(cleaned[index + 1]);
    const int c = cleaned[index + 2] == '=' ? -2 : value_of(cleaned[index + 2]);
    const int d = cleaned[index + 3] == '=' ? -2 : value_of(cleaned[index + 3]);
    if (a < 0 || b < 0 || c == -1 || d == -1) {
      return unexpected(Error::invalid_args("invalid base64 data"));
    }
    output.push_back(static_cast<char>((a << 2) | (b >> 4)));
    if (c >= 0) {
      output.push_back(static_cast<char>(((b & 0x0F) << 4) | (c >> 2)));
      if (d >= 0) output.push_back(static_cast<char>(((c & 0x03) << 6) | d));
    }
  }
  return output;
}

Result<void> verify_minisign(std::string_view data, std::string_view signature_text,
                             std::string_view public_key_text) {
  // ---- public key ---------------------------------------------------------
  std::string public_key_bytes;
  for (const auto& line : split_lines(public_key_text)) {
    if (line.empty() || is_comment(line)) continue;
    auto decoded = decode_minisign_base64(line);
    if (!decoded) continue;
    if (decoded->size() == 42) {
      public_key_bytes = *decoded;
      break;
    }
  }
  if (public_key_bytes.size() != 42) {
    return unexpected(Error::invalid_args("invalid minisign public key"));
  }
  const auto* public_key = reinterpret_cast<const std::uint8_t*>(public_key_bytes.data());
  if (public_key[0] != 'E' || public_key[1] != 'd') {
    return unexpected(Error::invalid_args("unsupported minisign public key algorithm"));
  }
  const std::uint8_t* key_id = public_key + 2;
  const std::uint8_t* raw_public_key = public_key + 10;

  // ---- signature file -----------------------------------------------------
  std::vector<std::string> lines = split_lines(signature_text);
  std::string signature_base64;
  std::string trusted_comment_line;
  std::string global_signature_base64;
  for (std::size_t index = 0; index < lines.size(); ++index) {
    const std::string& line = lines[index];
    if (line.rfind("trusted comment:", 0) == 0) {
      trusted_comment_line = line;
      if (index + 1 < lines.size()) global_signature_base64 = trim(lines[index + 1]);
      break;
    }
    if (line.rfind("untrusted comment:", 0) == 0) continue;
    if (!line.empty() && signature_base64.empty()) signature_base64 = trim(line);
  }
  if (signature_base64.empty()) {
    return unexpected(Error::invalid_args("minisign signature is missing"));
  }

  auto signature_bytes = decode_minisign_base64(signature_base64);
  if (!signature_bytes) return unexpected(signature_bytes.error());
  if (signature_bytes->size() != 74) {
    return unexpected(Error::invalid_args("invalid minisign signature length"));
  }
  auto* signature = reinterpret_cast<std::uint8_t*>(signature_bytes->data());
  // minisign 2.x: ED is the BLAKE2b-prehashed format, Ed is the legacy
  // raw-message format (see SIGALG / SIGALG_HASHED in minisign.h).
  const bool prehashed = signature[0] == 'E' && signature[1] == 'D';
  const bool legacy = signature[0] == 'E' && signature[1] == 'd';
  if (!prehashed && !legacy) {
    return unexpected(Error::invalid_args("unsupported minisign signature algorithm"));
  }
  if (std::memcmp(signature + 2, key_id, 8) != 0) {
    return unexpected(Error::invalid_args("minisign key id does not match the public key"));
  }
  std::uint8_t* raw_signature = signature + 10;

  if (prehashed) {
    const std::string digest = blake2b_512(data);
    if (ed25519_verify(raw_signature, reinterpret_cast<const std::uint8_t*>(digest.data()),
                       digest.size(), raw_public_key) == 0) {
      return unexpected(Error::invalid_args("minisign signature verification failed"));
    }
  } else {
    if (ed25519_verify(raw_signature, reinterpret_cast<const std::uint8_t*>(data.data()),
                       data.size(), raw_public_key) == 0) {
      return unexpected(Error::invalid_args("minisign signature verification failed"));
    }
  }

  // ---- global trusted-comment signature ------------------------------------
  if (!global_signature_base64.empty() && !trusted_comment_line.empty()) {
    auto global_signature = decode_minisign_base64(global_signature_base64);
    if (global_signature && global_signature->size() == 64) {
      std::vector<std::uint8_t> message(raw_signature, raw_signature + 64);
      const auto append = [&message](const std::string& text) {
        message.insert(message.end(), text.begin(), text.end());
      };
      // minisign versions differ on whether the "trusted comment: " prefix is
      // part of the signed payload; accept either encoding.
      std::vector<std::uint8_t> with_prefix = message;
      with_prefix.insert(with_prefix.end(), trusted_comment_line.begin(),
                         trusted_comment_line.end());
      std::vector<std::uint8_t> without_prefix = message;
      const std::string_view comment = trusted_comment_line;
      const std::size_t prefix_length = std::string_view("trusted comment: ").size();
      if (comment.size() > prefix_length) {
        without_prefix.insert(without_prefix.end(), comment.begin() + prefix_length, comment.end());
      }
      const auto* global_sig = reinterpret_cast<const std::uint8_t*>(global_signature->data());
      const bool ok =
          ed25519_verify(global_sig, with_prefix.data(), with_prefix.size(), raw_public_key) != 0 ||
          ed25519_verify(global_sig, without_prefix.data(), without_prefix.size(),
                         raw_public_key) != 0;
      if (!ok) {
        return unexpected(Error::invalid_args("minisign trusted comment signature failed"));
      }
    }
  }

  return {};
}

}  // namespace tauri::detail
