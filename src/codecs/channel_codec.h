// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "reader/byte_reader.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace psd::detail {

/// Bytes a sample occupies in a decoded channel: 1 for depth 1 and 8, 2 for
/// 16, 4 for 32. A 1-bit sample is expanded to one byte holding the stored bit.
[[nodiscard]] std::uint64_t decodedBytesPerSample(std::uint16_t depth,
                                                  std::uint64_t offset);

/// Decoded byte count for a planar channel at depth 1, 8, 16, or 32. For a
/// 1-bit channel this is `width * height`: the stored bits are expanded to one
/// byte per sample.
[[nodiscard]] std::uint64_t decodedChannelBytes(std::uint32_t width,
                                                 std::uint32_t height,
                                                 std::uint16_t depth,
                                                 std::uint64_t offset);

/// Stored (on-disk, uncompressed) row size. A 1-bit row is padded to a byte
/// boundary, so it holds `(width + 7) / 8` bytes.
[[nodiscard]] std::uint64_t storedChannelRowBytes(std::uint32_t width,
                                                   std::uint16_t depth,
                                                   std::uint64_t offset);

/// Stored (on-disk, uncompressed) plane size for one channel.
[[nodiscard]] std::uint64_t storedChannelBytes(std::uint32_t width,
                                                std::uint32_t height,
                                                std::uint16_t depth,
                                                std::uint64_t offset);

/// Expand 1-bit packed rows (MSB first, each row padded to a byte) to one byte
/// per sample holding the stored bit. The first `width` bits of every stored
/// row are used; padding bits are ignored.
[[nodiscard]] std::vector<std::byte>
unpackBits1(std::span<const std::byte> packed, std::uint32_t width,
            std::uint32_t height, std::uint64_t offset);

/// Whether a channel at `depth` may carry `compression`. 1-bit channels define
/// raw and RLE only; the ZIP codes have no defined bit packing.
[[nodiscard]] bool channelCompressionSupported(std::uint16_t depth,
                                               std::uint16_t compression);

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
/// through trailingInput rather than silently ignored. The result holds the
/// stored row bytes, so a 1-bit channel is still bit-packed.
[[nodiscard]] std::vector<std::byte>
decodeRleRows(Cursor& rowData, std::span<const std::uint32_t> rowCounts,
              std::uint32_t width, std::uint16_t depth, std::uint64_t offset,
              bool* trailingInput);

/// Convenience wrapper for a layer channel payload, which begins with its own
/// row-count table. A 1-bit channel is expanded to one byte per sample.
[[nodiscard]] std::vector<std::byte>
decodeRleChannel(std::span<const std::byte> payload, std::uint32_t width,
                 std::uint32_t height, std::uint16_t depth, bool isPsb,
                 std::uint64_t offset, bool* trailingInput);

} // namespace psd::detail
