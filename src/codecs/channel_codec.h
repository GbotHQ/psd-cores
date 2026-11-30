// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "reader/byte_reader.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psd::detail {

/// Decoded byte count for a planar channel at depth 8, 16, or 32.
[[nodiscard]] std::uint64_t decodedChannelBytes(std::uint32_t width,
                                                 std::uint32_t height,
                                                 std::uint16_t depth,
                                                 std::uint64_t offset);

/// Copy an uncompressed channel payload. Fails when the payload is shorter
/// than the channel; reports trailing input instead of failing when longer.
[[nodiscard]] std::vector<std::byte>
decodeRawChannel(std::span<const std::byte> payload, std::uint32_t width,
                 std::uint32_t height, std::uint16_t depth,
                 std::uint64_t offset, bool* trailingInput);

/// Read the RLE row-byte-count table (u16 for PSD, u32 for PSB).
[[nodiscard]] std::vector<std::uint32_t>
readRleCounts(Cursor& cursor, std::uint32_t rows, bool isPsb,
              std::uint64_t offset);

/// Decode PackBits rows using a pre-read count table. `rowData` is advanced
/// past exactly the bytes the counts describe; extra bytes are reported
/// through trailingInput rather than silently ignored.
[[nodiscard]] std::vector<std::byte>
decodeRleRows(Cursor& rowData, std::span<const std::uint32_t> rowCounts,
              std::uint32_t width, std::uint16_t depth, std::uint64_t offset,
              bool* trailingInput);

/// Convenience wrapper for a layer channel payload, which begins with its own
/// row-count table.
[[nodiscard]] std::vector<std::byte>
decodeRleChannel(std::span<const std::byte> payload, std::uint32_t width,
                 std::uint32_t height, std::uint16_t depth, bool isPsb,
                 std::uint64_t offset, bool* trailingInput);

} // namespace psd::detail
