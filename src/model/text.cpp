// SPDX-License-Identifier: BSD-2-Clause
#include "model/text.h"

#include "model/macroman_table.h"

#include <cstdint>

namespace psd::detail {
namespace {

[[nodiscard]] std::uint16_t readU16(std::span<const std::byte> bytes,
                                    std::size_t index) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[index]))
         << 8U) |
        static_cast<std::uint16_t>(
            std::to_integer<std::uint8_t>(bytes[index + 1])));
}

} // namespace

void appendUtf8(std::string& out, char32_t codePoint) {
    if (codePoint <= 0x7FU) {
        out.push_back(static_cast<char>(codePoint));
    } else if (codePoint <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (codePoint >> 6U)));
        out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
    } else if (codePoint <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (codePoint >> 12U)));
        out.push_back(
            static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (codePoint >> 18U)));
        out.push_back(
            static_cast<char>(0x80U | ((codePoint >> 12U) & 0x3FU)));
        out.push_back(
            static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
    }
}

std::string macRomanToUtf8(std::span<const std::byte> bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (std::byte rawByte : bytes) {
        const auto value = std::to_integer<std::uint8_t>(rawByte);
        if (value < 0x80U) {
            out.push_back(static_cast<char>(value));
        } else {
            appendUtf8(out, kMacRomanHigh[value - 0x80U]);
        }
    }
    return out;
}

std::string utf16BeToUtf8(std::span<const std::byte> bytes, bool* clean) {
    std::string out;
    out.reserve(bytes.size() / 2U);
    bool valid = true;
    std::size_t index = 0;
    while (index + 1U < bytes.size()) {
        const std::uint16_t unit = readU16(bytes, index);
        index += 2U;
        if (unit >= 0xD800U && unit <= 0xDBFFU) {
            if (index + 1U < bytes.size()) {
                const std::uint16_t low = readU16(bytes, index);
                if (low >= 0xDC00U && low <= 0xDFFFU) {
                    index += 2U;
                    const char32_t codePoint =
                        0x10000U +
                        ((static_cast<char32_t>(unit) - 0xD800U) << 10U) +
                        (static_cast<char32_t>(low) - 0xDC00U);
                    appendUtf8(out, codePoint);
                    continue;
                }
            }
            valid = false;
            appendUtf8(out, 0xFFFDU);
        } else if (unit >= 0xDC00U && unit <= 0xDFFFU) {
            valid = false;
            appendUtf8(out, 0xFFFDU);
        } else {
            appendUtf8(out, unit);
        }
    }
    if (index < bytes.size()) {
        valid = false;
        appendUtf8(out, 0xFFFDU);
    }
    if (clean != nullptr) {
        *clean = valid;
    }
    return out;
}

} // namespace psd::detail
