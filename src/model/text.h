// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psd::detail {

/// Convert MacRoman bytes to UTF-8. Every byte has a defined mapping.
[[nodiscard]] std::string macRomanToUtf8(std::span<const std::byte> bytes);

/// Convert UTF-8 to MacRoman bytes. Code points without a MacRoman mapping are
/// replaced with '?'; `lossy` reports whether any replacement occurred.
[[nodiscard]] std::string utf8ToMacRoman(std::string_view text,
                                        bool* lossy = nullptr);

/// Convert a big-endian UTF-16 byte sequence to UTF-8. Unpaired surrogates and
/// a trailing odd byte are replaced with U+FFFD; `clean` reports whether the
/// input was well formed.
[[nodiscard]] std::string utf16BeToUtf8(std::span<const std::byte> bytes,
                                        bool* clean = nullptr);

/// Big-endian UTF-16 encoding used by PSD `luni` blocks. `codeUnits` is the
/// number of UTF-16 code units, which is the value stored in the block's
/// 4-byte character count. Invalid UTF-8 is replaced with U+FFFD and reported
/// through `clean`.
struct Utf16Text {
    std::vector<std::byte> bytes;
    std::uint32_t codeUnits = 0;
    bool clean = true;
};

[[nodiscard]] Utf16Text utf8ToUtf16Be(std::string_view text);

void appendUtf8(std::string& out, char32_t codePoint);

} // namespace psd::detail
