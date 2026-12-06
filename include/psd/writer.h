// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/diagnostics.h"
#include "psd/model.h"
#include "psd/result.h"

#include <cstdint>
#include <filesystem>
#include <ostream>

namespace psd {

/// Sample-depth conversion policy when WriteOptions::depth differs from
/// Document::header.depth.
///
/// The writer never converts samples unless the caller asks for it. With
/// `None`, a requested output depth other than the document depth fails with
/// ErrorCode::UnsupportedFeature.
enum class SampleConversion : std::uint8_t {
    /// No conversion. WriteOptions::depth must equal the document depth (or be
    /// 0, which selects it).
    None,
    /// Rescale every channel to WriteOptions::depth. Defined pairs and
    /// rounding:
    ///
    /// - 8 -> 16: `v16 = v8 * 257` (exact; the endpoints map to 0 and 65535).
    /// - 16 -> 8: `v8 = (v16 + 128) / 257` (round to nearest, .5 up; the same
    ///   value as `round(v16 * 255 / 65535)`).
    /// - 32 -> 16: clamp to [0, 1], then `round(v * 65535)` (.5 up).
    /// - 32 -> 8: clamp to [0, 1], then `round(v * 255)` (.5 up).
    ///
    /// Values outside [0, 1] clamp to the endpoints, so a 32-bit HDR document
    /// loses its overrange. Positive infinity becomes the maximum, negative
    /// infinity and NaN become 0.
    /// 8 -> 32, 16 -> 32, and any conversion to or from a 1-bit Bitmap channel
    /// are rejected with ErrorCode::UnsupportedFeature. The depth must also
    /// remain legal for the color mode (Indexed is 8-bit, Bitmap is 1-bit).
    Rescale,
};

/// Serialization options.
///
/// The writer serializes PSD (version 1) and PSB (version 2) documents in the
/// color modes the reader accepts: Bitmap (depth 1), Grayscale, Indexed, RGB,
/// CMYK, Multichannel, Duotone, and Lab at 8/16/32 bits as the mode allows.
/// Channel samples are stored in their native big-endian form; depth changes
/// happen only when `sampleConversion` is `Rescale`.
struct WriteOptions {
    /// Output bit depth. 0 follows Document::header.depth. A different value
    /// requires SampleConversion::Rescale and resamples every channel with the
    /// rounding documented on SampleConversion.
    std::uint16_t depth = 0;
    /// 1 for PSD, 2 for PSB. This is an output choice independent of
    /// Document::header.version.
    std::uint16_t version = 1;
    /// How to handle WriteOptions::depth differing from the document depth.
    SampleConversion sampleConversion = SampleConversion::None;
    /// Write preserved resource, global, and layer additional-info blocks that
    /// this release does not interpret. When false those blocks are omitted
    /// and reported through the optional Diagnostics sink.
    bool preserveUnknown = true;
    /// Write the merged image section from Document::composite. There is no
    /// implicit compose pass: when this is true the caller must supply a
    /// complete composite or the write fails with NotImplemented.
    bool writeComposite = true;
};

/// Serialize a document as PSD or PSB.
///
/// The complete file is validated and encoded in memory before the destination
/// is touched. On failure the stream receives no bytes and the path overload
/// leaves an existing destination unchanged and creates no partial file.
///
/// Channels are written with the compression recorded on each Channel
/// (`Raw`, `RLE`, `Zip`, or `ZipPrediction`); a 1-bit channel accepts raw and
/// RLE only. The merged image uses ImageData::compression. ZIP output uses one
/// zlib stream for the merged composite and one per layer channel, which is a
/// framing the reader accepts. A build configured with
/// `PSD_CORE_ENABLE_ZIP=OFF` has no deflate: a `Zip` or `ZipPrediction` request
/// then fails with ErrorCode::UnsupportedFeature and a message naming the
/// option, and the writer never substitutes another compression for it. Raw
/// and RLE channels write normally in that build.
///
/// A model with group nesting deeper than kMaxLayerDepth is rejected with
/// ErrorCode::UnsupportedFeature; flatten the tree first.
///
/// Optional writer observations (dropped preserved blocks, substituted name
/// characters, 1-bit packing, duotone data) are appended to `diagnostics`; the
/// function never mutates the document. Errors carry the failing layer path or
/// block key in the message.
[[nodiscard]] Result<void> write(const Document& document,
                                 const WriteOptions& options,
                                 std::ostream& output,
                                 Diagnostics* diagnostics = nullptr);

[[nodiscard]] Result<void> write(const Document& document,
                                 const WriteOptions& options,
                                 const std::filesystem::path& path,
                                 Diagnostics* diagnostics = nullptr);

} // namespace psd
