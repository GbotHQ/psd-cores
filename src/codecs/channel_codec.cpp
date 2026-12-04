// SPDX-License-Identifier: BSD-2-Clause
#include "codecs/channel_codec.h"

#include <limits>
#include <string>

namespace psd::detail {
namespace {

[[nodiscard]] std::size_t rowBytesFor(std::uint32_t width, std::uint16_t depth,
                                      std::uint64_t offset) {
    switch (depth) {
        case 1U:
            return (static_cast<std::size_t>(width) + 7U) / 8U;
        case 8U:
            return static_cast<std::size_t>(width);
        case 16U:
            return static_cast<std::size_t>(width) * 2U;
        case 32U:
            return static_cast<std::size_t>(width) * 4U;
        default:
            throw ParseError(ErrorCode::UnsupportedFeature,
                             "unsupported channel depth " +
                                 std::to_string(depth),
                             offset);
    }
}

void decodePackBitsRow(std::span<const std::byte> row, std::size_t rowBytes,
                       std::span<std::byte> out, std::uint64_t offset) {
    std::size_t in = 0;
    std::size_t written = 0;
    while (written < rowBytes) {
        if (in >= row.size()) {
            throw ParseError(ErrorCode::Malformed,
                             "RLE row ended before producing " +
                                 std::to_string(rowBytes) + " bytes (" +
                                 std::to_string(written) + " written)",
                             offset);
        }
        const auto control = static_cast<std::int8_t>(byteToU8(row[in++]));
        if (control >= 0) {
            const auto count = static_cast<std::size_t>(control) + 1U;
            if (count > row.size() - in) {
                throw ParseError(ErrorCode::Malformed,
                                 "RLE literal run exceeds compressed row",
                                 offset);
            }
            if (count > rowBytes - written) {
                throw ParseError(
                    ErrorCode::Malformed,
                    "RLE literal run overruns decoded row size",
                    offset);
            }
            for (std::size_t i = 0; i < count; ++i) {
                out[written + i] = row[in + i];
            }
            in += count;
            written += count;
        } else if (control != -128) {
            const auto count = static_cast<std::size_t>(1 - control);
            if (in >= row.size()) {
                throw ParseError(ErrorCode::Malformed,
                                 "RLE repeat run has no value byte", offset);
            }
            if (count > rowBytes - written) {
                throw ParseError(ErrorCode::Malformed,
                                 "RLE repeat run overruns decoded row size",
                                 offset);
            }
            for (std::size_t i = 0; i < count; ++i) {
                out[written + i] = row[in];
            }
            ++in;
            written += count;
        }
        // -128 is a no-op.
    }
}

} // namespace

std::uint64_t decodedBytesPerSample(std::uint16_t depth,
                                    std::uint64_t offset) {
    switch (depth) {
        case 1U:
        case 8U:
            return 1U;
        case 16U:
            return 2U;
        case 32U:
            return 4U;
        default:
            throw ParseError(ErrorCode::UnsupportedFeature,
                             "unsupported channel depth " +
                                 std::to_string(depth),
                             offset);
    }
}

std::uint64_t storedChannelRowBytes(std::uint32_t width, std::uint16_t depth,
                                    std::uint64_t offset) {
    if (depth == 1U) {
        return (static_cast<std::uint64_t>(width) + 7U) / 8U;
    }
    return checkedMul(static_cast<std::uint64_t>(width),
                      decodedBytesPerSample(depth, offset), offset,
                      "channel row size");
}

std::uint64_t storedChannelBytes(std::uint32_t width, std::uint32_t height,
                                 std::uint16_t depth, std::uint64_t offset) {
    return checkedMul(storedChannelRowBytes(width, depth, offset),
                      static_cast<std::uint64_t>(height), offset,
                      "stored channel size");
}

std::uint64_t decodedChannelBytes(std::uint32_t width, std::uint32_t height,
                                  std::uint16_t depth, std::uint64_t offset) {
    const std::uint64_t bytesPerSample =
        decodedBytesPerSample(depth, offset);
    return checkedMul(checkedMul(width, height, offset, "channel pixel count"),
                      bytesPerSample, offset, "channel byte size");
}

bool channelCompressionSupported(std::uint16_t depth,
                                 std::uint16_t compression) {
    if (compression > 3U) {
        return false;
    }
    if (depth == 1U) {
        // A 1-bit payload is bit-packed; the ZIP codes in the specification
        // are defined for whole-byte samples only.
        return compression == 0U || compression == 1U;
    }
    return true;
}

std::vector<std::byte> unpackBits1(std::span<const std::byte> packed,
                                   std::uint32_t width, std::uint32_t height,
                                   std::uint64_t offset) {
    const std::uint64_t rowBytes = storedChannelRowBytes(width, 1U, offset);
    const std::uint64_t expected = checkedMul(
        rowBytes, static_cast<std::uint64_t>(height), offset,
        "1-bit channel size");
    if (packed.size() < expected) {
        throw ParseError(
            ErrorCode::Truncated,
            "1-bit channel is shorter than its declared dimensions (" +
                std::to_string(packed.size()) + " bytes, expected " +
                std::to_string(expected) + ")",
            offset);
    }
    std::vector<std::byte> result(
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::byte* row =
            packed.data() + static_cast<std::size_t>(y) *
                                static_cast<std::size_t>(rowBytes);
        std::byte* out =
            result.data() + static_cast<std::size_t>(y) *
                                static_cast<std::size_t>(width);
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t value = byteToU8(
                row[static_cast<std::size_t>(x) / 8U]);
            const auto bit =
                static_cast<std::uint8_t>(7U - (x % 8U));
            out[x] = static_cast<std::byte>((value >> bit) & 1U);
        }
    }
    return result;
}

std::vector<std::byte> decodeRawChannel(std::span<const std::byte> payload,
                                        std::uint32_t width,
                                        std::uint32_t height,
                                        std::uint16_t depth,
                                        std::uint64_t offset,
                                        bool* trailingInput) {
    const std::uint64_t stored =
        storedChannelBytes(width, height, depth, offset);
    if (payload.size() < stored) {
        throw ParseError(
            ErrorCode::Truncated,
            "raw channel is shorter than its declared dimensions (" +
                std::to_string(payload.size()) + " bytes, expected " +
                std::to_string(stored) + ")",
            offset);
    }
    if (trailingInput != nullptr) {
        *trailingInput = payload.size() > stored;
    }
    if (depth == 1U) {
        return unpackBits1(
            payload.first(static_cast<std::size_t>(stored)), width, height,
            offset);
    }
    std::vector<std::byte> result(payload.begin(),
                                  payload.begin() +
                                      static_cast<std::ptrdiff_t>(stored));
    return result;
}

std::vector<std::uint32_t> readRleCounts(Cursor& cursor, std::uint32_t rows,
                                         bool isPsb, std::uint64_t offset) {
    std::vector<std::uint32_t> counts;
    counts.reserve(rows);
    for (std::uint32_t row = 0; row < rows; ++row) {
        const std::uint64_t count = isPsb ? cursor.u32("RLE row count")
                                          : cursor.u16("RLE row count");
        if (count > std::numeric_limits<std::uint32_t>::max()) {
            throw ParseError(ErrorCode::Malformed,
                             "RLE row count does not fit 32 bits", offset);
        }
        counts.push_back(static_cast<std::uint32_t>(count));
    }
    return counts;
}

std::vector<std::byte>
decodeRleRows(Cursor& rowData, std::span<const std::uint32_t> rowCounts,
              std::uint32_t width, std::uint16_t depth, std::uint64_t offset,
              bool* trailingInput) {
    const std::size_t rowBytes = rowBytesFor(width, depth, offset);
    const std::uint64_t total =
        checkedMul(static_cast<std::uint64_t>(rowBytes), rowCounts.size(),
                   offset, "decoded RLE channel size");
    if (total > std::numeric_limits<std::size_t>::max()) {
        throw ParseError(ErrorCode::Malformed,
                         "decoded RLE channel does not fit address space",
                         offset);
    }
    std::vector<std::byte> result(static_cast<std::size_t>(total));
    std::size_t outputPosition = 0;
    for (std::size_t row = 0; row < rowCounts.size(); ++row) {
        const auto compressed = rowData.bytes(
            rowCounts[row],
            "RLE row data " + std::to_string(row));
        if (rowBytes == 0U && compressed.empty()) {
            continue;
        }
        decodePackBitsRow(compressed, rowBytes,
                          std::span<std::byte>(result.data() + outputPosition,
                                               rowBytes),
                          offset);
        outputPosition += rowBytes;
    }
    if (trailingInput != nullptr) {
        *trailingInput = !rowData.empty();
    }
    return result;
}

std::vector<std::byte>
decodeRleChannel(std::span<const std::byte> payload, std::uint32_t width,
                 std::uint32_t height, std::uint16_t depth, bool isPsb,
                 std::uint64_t offset, bool* trailingInput) {
    if (payload.size() <
        static_cast<std::size_t>(height) * (isPsb ? 4U : 2U)) {
        throw ParseError(ErrorCode::Truncated,
                         "RLE channel is shorter than its row-count table",
                         offset);
    }
    Cursor cursor(payload, offset);
    const auto counts = readRleCounts(cursor, height, isPsb, offset);
    bool rowTrailing = false;
    auto result =
        decodeRleRows(cursor, counts, width, depth, offset, &rowTrailing);
    if (trailingInput != nullptr) {
        *trailingInput = rowTrailing;
    }
    if (depth == 1U) {
        return unpackBits1(result, width, height, offset);
    }
    return result;
}

} // namespace psd::detail
