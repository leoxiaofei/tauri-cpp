// Copyright 2019-2026 Tauri-C++ contributors
// SPDX-License-Identifier: MIT OR Apache-2.0
//
// minisign (ed25519) signature verification for the updater.
#pragma once

#include <string>
#include <string_view>

#include "tauri/error.hpp"

namespace tauri::detail {

/// Decodes standard base64 (padding optional). Returns bytes or an error.
Result<std::string> base64_decode(std::string_view text);

/// Verifies a minisign signature file against `data` and a minisign public key
/// (the `.pub` file content or its base64 line). Supports the prehashed `Ed`
/// (BLAKE2b-512) and legacy `ED` signature algorithms, and checks the global
/// trusted-comment signature when present.
Result<void> verify_minisign(std::string_view data, std::string_view signature_text,
                             std::string_view public_key_text);

}  // namespace tauri::detail
