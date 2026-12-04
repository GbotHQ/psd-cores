// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace psd::detail {

/// One complete zlib stream inflated from a channel payload.
struct InflatedStream {
    std::vector<std::byte> bytes;
    /// Compressed bytes the stream used, including the zlib and Adler-32
    /// trailers. Bytes after this point belong to the caller: the next
    /// channel's stream for a per-channel composite, or trailing data.
    std::size_t consumed = 0;
};

/// Inflate one complete zlib stream, refusing to produce more than `maxBytes`.
///
/// A well-formed stream that ends with fewer bytes than `maxBytes` is not an
/// error here; the caller compares the size against what the channel declares.
/// A corrupt, truncated, or oversized stream throws ParseError at `offset`
/// with `what` naming the data being decoded, so the caller never sees partial
/// output.
[[nodiscard]] InflatedStream
inflateZlibStream(std::span<const std::byte> payload, std::uint64_t maxBytes,
                  std::uint64_t offset, std::string_view what);

/// Reverse the PSD "ZIP with prediction" filter in place.
///
/// `data` holds `rows` rows of `width` big-endian samples at `depth`; callers
/// pass the merged composite as `height * channels` rows because that is
/// exactly how its planes are laid out. 8-bit data differences bytes, 16-bit
/// data differences big-endian 16-bit samples, and 32-bit data differences the
/// bytes of a row that Photoshop stores as four de-interleaved byte planes.
/// The inverse also restores the interleaved (big-endian binary32) sample
/// order for 32-bit data. All arithmetic wraps at the sample width, which is
/// defined for unsigned values and is how the filter was encoded.
void reverseZipPrediction(std::span<std::byte> data, std::uint32_t width,
                          std::uint64_t rows, std::uint16_t depth,
                          std::uint64_t offset);

/// Apply the PSD "ZIP with prediction" filter in place: the encoder side of
/// reverseZipPrediction, with the same row layout and defined wrapping.
void applyZipPrediction(std::span<std::byte> data, std::uint32_t width,
                        std::uint64_t rows, std::uint16_t depth,
                        std::uint64_t offset);

/// Deflate one zlib stream with a default compression level. `offset` and
/// `what` only describe a failure.
[[nodiscard]] std::vector<std::byte>
encodeZlibStream(std::span<const std::byte> payload, std::uint64_t offset,
                 std::string_view what);

/// Decode one layer or mask channel payload (compression 2 or 3) to planar
/// sample bytes in the document's native big-endian sample order.
///
/// `payload` is the channel data after its 2-byte compression field. The
/// stream must inflate to exactly the channel's declared size; a short stream
/// fails with Truncated, a stream that expands past the declared size fails
/// with Malformed, and a corrupt stream fails with Malformed. `trailingInput`
/// reports compressed bytes after the stream, which is a diagnostic rather
/// than an error (some writers pad the channel). 1-bit channels are rejected
/// with UnsupportedFeature: the ZIP codes have no defined bit packing.
[[nodiscard]] std::vector<std::byte>
decodeZipChannel(std::span<const std::byte> payload, std::uint32_t width,
                 std::uint32_t height, std::uint16_t depth, bool prediction,
                 std::uint64_t offset, bool* trailingInput);

/// Encode one channel payload (compression 2 or 3): copy `samples`, apply the
/// prediction filter when requested, and deflate the result. `samples` holds
/// `width * height` rows of native big-endian 8/16/32-bit samples.
[[nodiscard]] std::vector<std::byte>
encodeZipChannel(std::span<const std::byte> samples, std::uint32_t width,
                 std::uint32_t height, std::uint16_t depth, bool prediction,
                 std::uint64_t offset);

/// Decode the merged image ZIP payload for a document with `channelCount`
/// planes of `width` x `height` samples at `depth`.
///
/// Photoshop's specification does not pin how the planes are framed inside the
/// merged section, and both framings occur in the wild: one zlib stream for all
/// planes (what psd-tools writes) and one stream per plane (what a per-channel
/// compressor emits). The first stream is probed to distinguish them, so both
/// read. `consumed` receives the compressed bytes the streams used; anything
/// after them is the caller's trailing data. Prediction is applied per row over
/// the concatenated planes, which is identical for either framing because each
/// plane starts on a row boundary.
[[nodiscard]] std::vector<std::byte>
decodeZipComposite(std::span<const std::byte> payload, std::uint32_t width,
                   std::uint32_t height, std::uint16_t depth,
                   std::uint32_t channelCount, bool prediction,
                   std::uint64_t offset, std::size_t* consumed);

} // namespace psd::detail
