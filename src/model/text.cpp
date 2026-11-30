// SPDX-License-Identifier: BSD-2-Clause
#include "model/text.h"

#include "model/macroman_table.h"

#include <cstdint>
#include <string_view>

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

struct Utf8Unit {
    char32_t codePoint = 0xFFFDU;
    std::size_t length = 1;
    bool valid = false;
};

[[nodiscard]] bool isContinuation(unsigned char value) noexcept {
    return (value & 0xC0U) == 0x80U;
}

/// Decode one UTF-8 unit. Invalid sequences consume a single byte and decode
/// to U+FFFD so that surrounding text is preserved.
[[nodiscard]] Utf8Unit decodeUtf8(std::string_view text,
                                  std::size_t index) noexcept {
    const auto first = static_cast<unsigned char>(text[index]);
    if (first < 0x80U) {
        return {static_cast<char32_t>(first), 1, true};
    }
    if (first >= 0xC2U && first <= 0xDFU) {
        if (index + 1U < text.size()) {
            const auto second =
                static_cast<unsigned char>(text[index + 1U]);
            if (isContinuation(second)) {
                const char32_t codePoint =
                    (static_cast<char32_t>(first & 0x1FU) << 6U) |
                    static_cast<char32_t>(second & 0x3FU);
                return {codePoint, 2, true};
            }
        }
        return {};
    }
    if (first >= 0xE0U && first <= 0xEFU) {
        if (index + 2U < text.size()) {
            const auto second =
                static_cast<unsigned char>(text[index + 1U]);
            const auto third =
                static_cast<unsigned char>(text[index + 2U]);
            if (isContinuation(second) && isContinuation(third)) {
                const char32_t codePoint =
                    (static_cast<char32_t>(first & 0x0FU) << 12U) |
                    (static_cast<char32_t>(second & 0x3FU) << 6U) |
                    static_cast<char32_t>(third & 0x3FU);
                if (codePoint >= 0x800U && codePoint <= 0xFFFFU &&
                    (codePoint < 0xD800U || codePoint > 0xDFFFU)) {
                    return {codePoint, 3, true};
                }
            }
        }
        return {};
    }
    if (first >= 0xF0U && first <= 0xF4U) {
        if (index + 3U < text.size()) {
            const auto second =
                static_cast<unsigned char>(text[index + 1U]);
            const auto third =
                static_cast<unsigned char>(text[index + 2U]);
            const auto fourth =
                static_cast<unsigned char>(text[index + 3U]);
            if (isContinuation(second) && isContinuation(third) &&
                isContinuation(fourth)) {
                const char32_t codePoint =
                    (static_cast<char32_t>(first & 0x07U) << 18U) |
                    (static_cast<char32_t>(second & 0x3FU) << 12U) |
                    (static_cast<char32_t>(third & 0x3FU) << 6U) |
                    static_cast<char32_t>(fourth & 0x3FU);
                if (codePoint >= 0x10000U && codePoint <= 0x10FFFFU) {
                    return {codePoint, 4, true};
                }
            }
        }
        return {};
    }
    return {};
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

std::string utf8ToMacRoman(std::string_view text, bool* lossy) {
    std::string out;
    out.reserve(text.size());
    bool allMapped = true;
    std::size_t index = 0;
    while (index < text.size()) {
        const Utf8Unit unit = decodeUtf8(text, index);
        index += unit.length;
        if (!unit.valid) {
            allMapped = false;
        }
        const char32_t codePoint = unit.codePoint;
        if (codePoint <= 0x7FU) {
            out.push_back(static_cast<char>(codePoint));
            continue;
        }
        bool mapped = false;
        for (std::size_t high = 0; high < 128U; ++high) {
            if (kMacRomanHigh[high] == codePoint) {
                out.push_back(static_cast<char>(0x80U + high));
                mapped = true;
                break;
            }
        }
        if (!mapped) {
            out.push_back('?');
            allMapped = false;
        }
    }
    if (lossy != nullptr) {
        *lossy = !allMapped;
    }
    return out;
}

Utf16Text utf8ToUtf16Be(std::string_view text) {
    Utf16Text result;
    result.bytes.reserve(text.size() * 2U);
    std::size_t index = 0;
    while (index < text.size()) {
        const Utf8Unit unit = decodeUtf8(text, index);
        index += unit.length;
        if (!unit.valid) {
            result.clean = false;
        }
        const char32_t codePoint = unit.codePoint;
        if (codePoint <= 0xFFFFU) {
            result.bytes.push_back(
                static_cast<std::byte>((codePoint >> 8U) & 0xFFU));
            result.bytes.push_back(
                static_cast<std::byte>(codePoint & 0xFFU));
            ++result.codeUnits;
        } else {
            const char32_t adjusted = codePoint - 0x10000U;
            const auto high = static_cast<std::uint16_t>(
                0xD800U + ((adjusted >> 10U) & 0x3FFU));
            const auto low = static_cast<std::uint16_t>(
                0xDC00U + (adjusted & 0x3FFU));
            result.bytes.push_back(
                static_cast<std::byte>((high >> 8U) & 0xFFU));
            result.bytes.push_back(static_cast<std::byte>(high & 0xFFU));
            result.bytes.push_back(
                static_cast<std::byte>((low >> 8U) & 0xFFU));
            result.bytes.push_back(static_cast<std::byte>(low & 0xFFU));
            result.codeUnits += 2U;
        }
    }
    return result;
}

} // namespace psd::detail
