// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/result.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace psd::detail {

/// Internal parsing failure. Caught at the public API boundary and converted
/// to Result<T>; it never escapes the library.
class ParseError final : public std::exception {
public:
    ParseError(ErrorCode code, std::string message, std::uint64_t offset)
        : code_(code), message_(std::move(message)), offset_(offset) {}

    [[nodiscard]] const char* what() const noexcept override {
        return message_.c_str();
    }
    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
    [[nodiscard]] std::uint64_t offset() const noexcept { return offset_; }

private:
    ErrorCode code_;
    std::string message_;
    std::uint64_t offset_;
};

[[nodiscard]] inline std::uint8_t byteToU8(std::byte value) noexcept {
    return std::to_integer<std::uint8_t>(value);
}

/// Bounds-checked big-endian cursor. Sub-cursors are bounded and cannot read
/// outside their slice; absolute offsets are preserved for diagnostics.
class Cursor {
public:
    Cursor() = default;
    explicit Cursor(std::span<const std::byte> data, std::uint64_t base = 0)
        : data_(data.data()), size_(data.size()), base_(base) {}

    [[nodiscard]] std::size_t position() const noexcept { return position_; }
    [[nodiscard]] std::size_t remaining() const noexcept {
        return size_ - position_;
    }
    [[nodiscard]] std::uint64_t offset() const noexcept {
        return base_ + position_;
    }
    [[nodiscard]] bool empty() const noexcept { return position_ == size_; }
    [[nodiscard]] const std::byte* current() const noexcept {
        return data_ + position_;
    }

    [[nodiscard]] std::uint8_t u8(std::string_view what = "byte") {
        require(1, what);
        return byteToU8(data_[position_++]);
    }
    [[nodiscard]] std::int8_t i8(std::string_view what = "byte") {
        return static_cast<std::int8_t>(u8(what));
    }
    [[nodiscard]] std::uint16_t u16(std::string_view what = "uint16") {
        require(2, what);
        const auto hi = static_cast<std::uint16_t>(byteToU8(data_[position_]));
        const auto lo =
            static_cast<std::uint16_t>(byteToU8(data_[position_ + 1]));
        position_ += 2;
        return static_cast<std::uint16_t>((hi << 8U) | lo);
    }
    [[nodiscard]] std::int16_t i16(std::string_view what = "int16") {
        return static_cast<std::int16_t>(u16(what));
    }
    [[nodiscard]] std::uint32_t u32(std::string_view what = "uint32") {
        require(4, what);
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            value = (value << 8U) | byteToU8(data_[position_ + i]);
        }
        position_ += 4;
        return value;
    }
    [[nodiscard]] std::int32_t i32(std::string_view what = "int32") {
        return static_cast<std::int32_t>(u32(what));
    }
    [[nodiscard]] std::uint64_t u64(std::string_view what = "uint64") {
        require(8, what);
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < 8; ++i) {
            value = (value << 8U) | byteToU8(data_[position_ + i]);
        }
        position_ += 8;
        return value;
    }
    [[nodiscard]] std::int64_t i64(std::string_view what = "int64") {
        return static_cast<std::int64_t>(u64(what));
    }

    [[nodiscard]] std::span<const std::byte> bytes(std::size_t count,
                                                   std::string_view what) {
        require(count, what);
        const std::span<const std::byte> result(data_ + position_, count);
        position_ += count;
        return result;
    }
    void skip(std::size_t count, std::string_view what) {
        require(count, what);
        position_ += count;
    }
    /// Bounded sub-reader over the next `count` bytes. The parent advances.
    [[nodiscard]] Cursor sub(std::size_t count, std::string_view what) {
        require(count, what);
        Cursor child(std::span<const std::byte>(data_ + position_, count),
                     base_ + position_);
        position_ += count;
        return child;
    }
    [[nodiscard]] std::array<char, 4> fourcc(std::string_view what) {
        const auto raw = bytes(4, what);
        std::array<char, 4> result{};
        for (std::size_t i = 0; i < 4; ++i) {
            result[i] = static_cast<char>(byteToU8(raw[i]));
        }
        return result;
    }
    [[nodiscard]] std::string rawString(std::size_t count,
                                        std::string_view what) {
        const auto raw = bytes(count, what);
        return std::string(reinterpret_cast<const char*>(raw.data()), raw.size());
    }

    /// Skip zero padding only; nonzero padding is reported to the caller.
    [[nodiscard]] bool skipZeroPadding(std::size_t alignment) {
        const std::size_t remainder = position_ % alignment;
        if (remainder == 0U) {
            return true;
        }
        const std::size_t pad = alignment - remainder;
        if (remaining() < pad) {
            return false;
        }
        for (std::size_t i = 0; i < pad; ++i) {
            if (byteToU8(data_[position_ + i]) != 0U) {
                return false;
            }
        }
        position_ += pad;
        return true;
    }

    /// Peek up to four bytes without advancing.
    [[nodiscard]] std::array<char, 4> peekFourcc() const noexcept {
        std::array<char, 4> result{};
        const std::size_t count = remaining() < 4 ? remaining() : 4;
        for (std::size_t i = 0; i < count; ++i) {
            result[i] = static_cast<char>(byteToU8(data_[position_ + i]));
        }
        return result;
    }

private:
    void require(std::size_t count, std::string_view what) const {
        if (count > remaining()) {
            throw ParseError(
                ErrorCode::Truncated,
                "unexpected end of data while reading " + std::string(what) +
                    " (" + std::to_string(count) + " bytes needed, " +
                    std::to_string(remaining()) + " available)",
                base_ + position_);
        }
    }

    const std::byte* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t position_ = 0;
    std::uint64_t base_ = 0;
};

/// Checked multiplication for decoded sizes.
[[nodiscard]] inline std::uint64_t checkedMul(std::uint64_t left,
                                               std::uint64_t right,
                                               std::uint64_t offset,
                                               std::string_view what) {
    if (left != 0U && right > UINT64_MAX / left) {
        throw ParseError(ErrorCode::Malformed,
                         "size overflow while computing " + std::string(what),
                         offset);
    }
    return left * right;
}

} // namespace psd::detail
