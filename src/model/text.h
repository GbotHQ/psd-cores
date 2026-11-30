// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace psd::detail {

/// Convert MacRoman bytes to UTF-8. Every byte has a defined mapping.
[[nodiscard]] std::string macRomanToUtf8(std::span<const std::byte> bytes);

/// Convert a big-endian UTF-16 byte sequence to UTF-8. Unpaired surrogates and
/// a trailing odd byte are replaced with U+FFFD; `clean` reports whether the
/// input was well formed.
[[nodiscard]] std::string utf16BeToUtf8(std::span<const std::byte> bytes,
                                        bool* clean = nullptr);

void appendUtf8(std::string& out, char32_t codePoint);

} // namespace psd::detail
