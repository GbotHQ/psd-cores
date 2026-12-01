// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/diagnostics.h"
#include "psd/model.h"
#include "psd/result.h"

#include <cstdint>
#include <filesystem>
#include <ostream>

namespace psd {

/// Serialization options.
///
/// v1 writes PSD (version 1) and PSB (version 2) documents in RGB and
/// grayscale at 8 or 16 bits per channel. Channel samples are never converted:
/// `depth` selects the native document depth (0) or must equal it. A 32-bit
/// document, CMYK/Lab/other color mode, or a ZIP-compressed channel is
/// rejected with a clear error; this release writes raw and RLE channels
/// only.
struct WriteOptions {
    /// Output bit depth. 0 follows Document::header.depth. This release writes
    /// 8- and 16-bit samples only and does not requantize.
    std::uint16_t depth = 0;
    /// 1 for PSD, 2 for PSB. This is an output choice independent of
    /// Document::header.version.
    std::uint16_t version = 1;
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
/// A model with group nesting deeper than kMaxLayerDepth is rejected with
/// ErrorCode::UnsupportedFeature; flatten the tree first.
///
/// Optional writer observations (dropped preserved blocks, substituted name
/// characters) are appended to `diagnostics`; the function never mutates the
/// document. Errors carry the failing layer path or block key in the message.
[[nodiscard]] Result<void> write(const Document& document,
                                 const WriteOptions& options,
                                 std::ostream& output,
                                 Diagnostics* diagnostics = nullptr);

[[nodiscard]] Result<void> write(const Document& document,
                                 const WriteOptions& options,
                                 const std::filesystem::path& path,
                                 Diagnostics* diagnostics = nullptr);

} // namespace psd
