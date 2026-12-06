// SPDX-License-Identifier: BSD-2-Clause
#include "psd/reader.h"

#include "codecs/channel_codec.h"
#if PSD_CORE_HAS_ZIP
#include "codecs/zip_codec.h"
#endif
#include "model/text.h"
#include "psd/version.h"
#include "reader/byte_reader.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <memory>
#include <new>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace psd {
namespace {

using detail::byteToU8;
using detail::checkedMul;
using detail::Cursor;
using detail::ParseError;

constexpr std::uint32_t kMaxDimension = 300000U;
constexpr std::uint16_t kMaxChannels = 56U;

/// Compression names this build can decode, for diagnostics about files that
/// use something else.
[[nodiscard]] std::string_view supportedCompressionText() noexcept {
#if PSD_CORE_HAS_ZIP
    return "raw, RLE, ZIP, and ZIP with prediction are supported";
#else
    return "raw and RLE are supported; this build has no ZIP support";
#endif
}

#if !PSD_CORE_HAS_ZIP
/// ZIP channel decoding is a build option. Without it, a ZIP-compressed
/// channel must not decode as empty or garbage data: the read fails and says
/// why. Raw and RLE documents read normally.
[[nodiscard]] ParseError zipNotBuiltError(std::uint16_t compression,
                                          std::uint64_t offset) {
    return ParseError(
        ErrorCode::UnsupportedFeature,
        std::string(compressionName(static_cast<Compression>(compression))) +
            "-compressed channel, but this psd-core build has no ZIP support "
            "(built with PSD_CORE_ENABLE_ZIP=OFF, or zlib was unavailable). "
            "Configure with -DPSD_CORE_ENABLE_ZIP=ON and zlib installed, or "
            "-DPSD_CORE_FETCH_ZLIB=ON to build a pinned zlib.",
        offset);
}

[[noreturn]] void throwZipNotBuilt(std::uint16_t compression,
                                   std::uint64_t offset) {
    throw zipNotBuiltError(compression, offset);
}
#endif

[[nodiscard]] bool fourccEquals(const std::array<char, 4>& code,
                                std::string_view text) {
    if (text.size() != 4U) {
        return false;
    }
    for (std::size_t i = 0; i < 4U; ++i) {
        if (code[i] != text[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool isTagSignature(const std::array<char, 4>& code) {
    return fourccEquals(code, "8BIM") || fourccEquals(code, "8B64");
}

[[nodiscard]] bool isResourceSignature(const std::array<char, 4>& code) {
    return fourccEquals(code, "8BIM") || fourccEquals(code, "MeSa") ||
           fourccEquals(code, "AgHg") || fourccEquals(code, "PHUT") ||
           fourccEquals(code, "DCSR");
}

[[nodiscard]] bool isBigKey(const std::array<char, 4>& key) {
    static constexpr std::array<std::string_view, 21> kBigKeys = {
        "cinf", "Mtrn", "artd", "lnk2", "Mt32", "pths", "Lr32",
        "lnkE", "lnk3", "FXid", "Lr16", "LMsk", "Alph", "FMsk",
        "FELS", "FEid", "extd", "Layr", "PxSD", "Mt16", "extn",
    };
    for (const auto text : kBigKeys) {
        if (fourccEquals(key, text)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] std::uint64_t readLength(Cursor& cursor, bool isPsb,
                                       std::string_view what) {
    return isPsb ? cursor.u64(what) : cursor.u32(what);
}

[[nodiscard]] std::string layerPath(std::uint32_t index,
                                    const std::string& unicodeName,
                                    const std::string& name) {
    std::string path = "layer[" + std::to_string(index) + "]";
    const std::string& display = unicodeName.empty() ? name : unicodeName;
    if (!display.empty()) {
        path += " \"";
        path += display;
        path += "\"";
    }
    return path;
}

class Budget {
public:
    explicit Budget(std::uint64_t limit) : limit_(limit) {}

    void charge(std::uint64_t amount, std::uint64_t offset,
                const std::string& scope) {
        if (amount > limit_ - used_) {
            throw ParseError(
                ErrorCode::MemoryBudgetExceeded,
                "decoded channel data exceeds the memory budget (" +
                    std::to_string(used_) + " + " + std::to_string(amount) +
                    " > " + std::to_string(limit_) + " bytes) for " + scope,
                offset);
        }
        used_ += amount;
    }

private:
    std::uint64_t limit_;
    std::uint64_t used_ = 0;
};

/// Where the merged image data lives, for a later composite channel decode.
struct LazyContext {
    bool hasComposite = false;
    std::uint64_t compositePayloadOffset = 0;
    std::uint64_t compositePayloadLength = 0;
};

[[nodiscard]] bool spanInside(std::span<const std::byte> bytes,
                              std::uint64_t offset,
                              std::uint64_t length) noexcept {
    return offset <= static_cast<std::uint64_t>(bytes.size()) &&
           length <= static_cast<std::uint64_t>(bytes.size()) - offset;
}

/// PSD v1 uses 16-bit and PSB v2 uses 32-bit RLE row counts. A channel span
/// does not carry the container version, so a caller-supplied file image is
/// sniffed at the header the reader already validated.
[[nodiscard]] bool isPsbImage(std::span<const std::byte> bytes) noexcept {
    return bytes.size() >= 6U && byteToU8(bytes[4]) == 0U &&
           byteToU8(bytes[5]) == 2U;
}

[[nodiscard]] std::string readPascalName(Cursor& cursor,
                                         std::size_t alignment,
                                         std::uint64_t offset,
                                         const std::string& path) {
    const std::uint8_t length = cursor.u8("Pascal string length");
    const auto raw = cursor.bytes(length, "Pascal string");
    std::string result = detail::macRomanToUtf8(raw);
    const std::size_t consumed = 1U + length;
    const std::size_t padding = (alignment - (consumed % alignment)) % alignment;
    if (cursor.remaining() < padding) {
        throw ParseError(ErrorCode::Truncated,
                         "Pascal string padding is truncated", offset);
    }
    cursor.skip(padding, "Pascal string padding");
    (void)path;
    return result;
}

struct ChannelSpec {
    std::int16_t id = 0;
    std::uint64_t length = 0;
};

struct ChannelBlob {
    std::int16_t id = 0;
    std::uint64_t length = 0;
    std::uint16_t compression = 0;
    std::uint64_t offset = 0;
    std::uint64_t payloadOffset = 0;
    std::span<const std::byte> payload;
};

struct RawRecord {
    Rect rect;
    std::vector<ChannelSpec> channelSpecs;
    std::array<char, 4> blendMode{{'n', 'o', 'r', 'm'}};
    std::uint8_t opacity = 255;
    std::uint8_t clipping = 0;
    std::uint8_t flags = 0;
    std::optional<Mask> mask;
    std::vector<std::byte> blendingRanges;
    std::string name;
    std::string unicodeName;
    std::vector<AdditionalInfo> tags;
    std::int32_t layerId = -1;
    std::uint8_t fillOpacity = 255;
    bool hasFillOpacity = false;
    SectionDivider divider = SectionDivider::None;
    LayerKind kind = LayerKind::Unknown;
    std::uint64_t recordOffset = 0;
    std::uint32_t index = 0;
    std::vector<ChannelBlob> blobs;
    std::vector<Channel> channels;
};

struct FlatLayerInfo {
    bool present = false;
    std::int16_t count = 0;
    std::vector<RawRecord> records;
};

[[nodiscard]] bool hasTag(const RawRecord& record, std::string_view key) {
    for (const auto& tag : record.tags) {
        if (fourccEquals(tag.key, key)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] LayerKind classify(const RawRecord& record) {
    if (record.divider == SectionDivider::OpenFolder ||
        record.divider == SectionDivider::ClosedFolder ||
        record.divider == SectionDivider::Bounding) {
        return LayerKind::Group;
    }
    if (hasTag(record, "TySh") || hasTag(record, "TyLr")) {
        return LayerKind::Text;
    }
    if (hasTag(record, "SoLd") || hasTag(record, "PlLd") ||
        hasTag(record, "SoLE")) {
        return LayerKind::SmartObject;
    }
    static constexpr std::array<std::string_view, 3> kFillKeys = {
        "SoCo", "GdFl", "PtFl"};
    for (const auto key : kFillKeys) {
        if (hasTag(record, key)) {
            return LayerKind::Fill;
        }
    }
    static constexpr std::array<std::string_view, 22> kAdjustmentKeys = {
        "brit", "levl", "curv", "expA", "vibA", "hue ", "hue2", "blnc",
        "blwh", "phfl", "mixr", "clrL", "nvrt", "post", "thrs", "grdm",
        "selc", "Chnl", "CgEd", "Adjs", "vstk", "vibA"};
    for (const auto key : kAdjustmentKeys) {
        if (hasTag(record, key)) {
            return LayerKind::Adjustment;
        }
    }
    if (!record.channelSpecs.empty()) {
        return LayerKind::Pixel;
    }
    return LayerKind::Unknown;
}

void readSemantics(RawRecord& record, Diagnostics& diagnostics) {
    const std::string path =
        layerPath(record.index, record.unicodeName, record.name);
    bool hasSectionBlend = false;
    std::array<char, 4> sectionBlend{{'n', 'o', 'r', 'm'}};
    for (const auto& tag : record.tags) {
        if (fourccEquals(tag.key, "luni")) {
            if (tag.data.size() < 4U) {
                diagnostics.add(Severity::Warning,
                                DiagnosticCode::MalformedBlock,
                                "luni block is shorter than its 4-byte length",
                                tag.offset, path);
                continue;
            }
            const std::uint32_t characterCount =
                (static_cast<std::uint32_t>(byteToU8(tag.data[0])) << 24U) |
                (static_cast<std::uint32_t>(byteToU8(tag.data[1])) << 16U) |
                (static_cast<std::uint32_t>(byteToU8(tag.data[2])) << 8U) |
                static_cast<std::uint32_t>(byteToU8(tag.data[3]));
            const std::uint64_t byteCount =
                static_cast<std::uint64_t>(characterCount) * 2U;
            if (byteCount > tag.data.size() - 4U) {
                diagnostics.add(Severity::Warning,
                                DiagnosticCode::TruncatedBlock,
                                "luni block claims " +
                                    std::to_string(characterCount) +
                                    " characters but is too short",
                                tag.offset, path);
            }
            const std::size_t available = static_cast<std::size_t>(
                std::min<std::uint64_t>(byteCount, tag.data.size() - 4U));
            bool clean = true;
            record.unicodeName = detail::utf16BeToUtf8(
                std::span<const std::byte>(tag.data.data() + 4U, available),
                &clean);
            if (!clean) {
                diagnostics.add(Severity::Warning,
                                DiagnosticCode::InvalidValue,
                                "layer name contains an unpaired UTF-16 "
                                "surrogate or a trailing byte",
                                tag.offset, path);
            }
        } else if (fourccEquals(tag.key, "lyid")) {
            if (tag.data.size() >= 4U) {
                record.layerId = static_cast<std::int32_t>(
                    (static_cast<std::uint32_t>(byteToU8(tag.data[0])) << 24U) |
                    (static_cast<std::uint32_t>(byteToU8(tag.data[1])) << 16U) |
                    (static_cast<std::uint32_t>(byteToU8(tag.data[2])) << 8U) |
                    static_cast<std::uint32_t>(byteToU8(tag.data[3])));
            } else {
                diagnostics.add(Severity::Warning,
                                DiagnosticCode::MalformedBlock,
                                "lyid block is shorter than 4 bytes",
                                tag.offset, path);
            }
        } else if (fourccEquals(tag.key, "lsct") ||
                   fourccEquals(tag.key, "lsdk")) {
            if (tag.data.size() >= 4U) {
                const std::uint32_t type =
                    (static_cast<std::uint32_t>(byteToU8(tag.data[0])) << 24U) |
                    (static_cast<std::uint32_t>(byteToU8(tag.data[1])) << 16U) |
                    (static_cast<std::uint32_t>(byteToU8(tag.data[2])) << 8U) |
                    static_cast<std::uint32_t>(byteToU8(tag.data[3]));
                if (type <= 3U) {
                    record.divider = static_cast<SectionDivider>(type);
                } else {
                    diagnostics.add(
                        Severity::Warning, DiagnosticCode::UnknownSectionDivider,
                        "unknown section divider type " + std::to_string(type),
                        tag.offset, path);
                }
                if (tag.data.size() >= 12U) {
                    bool signatureOk = true;
                    for (std::size_t i = 0; i < 4U; ++i) {
                        if (tag.data[4U + i] !=
                            static_cast<std::byte>("8BIM"[i])) {
                            signatureOk = false;
                            break;
                        }
                    }
                    if (signatureOk) {
                        for (std::size_t i = 0; i < 4U; ++i) {
                            sectionBlend[i] =
                                static_cast<char>(byteToU8(tag.data[8U + i]));
                        }
                        hasSectionBlend = true;
                    } else {
                        diagnostics.add(
                            Severity::Warning,
                            DiagnosticCode::MalformedBlock,
                            "section divider blend signature is not 8BIM",
                            tag.offset, path);
                    }
                }
            } else {
                diagnostics.add(Severity::Warning,
                                DiagnosticCode::MalformedBlock,
                                "section divider block is shorter than 4 bytes",
                                tag.offset, path);
            }
        } else if (fourccEquals(tag.key, "iOpa")) {
            if (!tag.data.empty()) {
                record.fillOpacity = byteToU8(tag.data[0]);
                record.hasFillOpacity = true;
            }
        }
    }
    if (record.divider != SectionDivider::None && hasSectionBlend) {
        // Group blend modes are authoritative in the lsct/lsdk block; the
        // enclosing layer record often carries 'norm'.
        record.blendMode = sectionBlend;
    }
    record.kind = classify(record);
}

void readTaggedBlocks(Cursor& cursor, const Header& header, bool global,
                      std::vector<AdditionalInfo>& out, Diagnostics& diagnostics,
                      std::uint64_t offset, const std::string& path) {
    while (!cursor.empty()) {
        if (cursor.remaining() < 8U) {
            if (cursor.remaining() <= 3U) {
                cursor.skip(cursor.remaining(), "tagged block padding");
                break;
            }
            diagnostics.add(Severity::Warning, DiagnosticCode::TrailingBytes,
                            "trailing bytes at the end of a tagged block list",
                            cursor.offset(), path);
            cursor.skip(cursor.remaining(), "trailing tagged block bytes");
            break;
        }
        const auto peek = cursor.peekFourcc();
        if (!isTagSignature(peek)) {
            bool allZero = true;
            for (std::size_t i = 0; i < cursor.remaining(); ++i) {
                if (byteToU8(cursor.current()[i]) != 0U) {
                    allZero = false;
                    break;
                }
            }
            if (!allZero) {
                diagnostics.add(
                    Severity::Warning, DiagnosticCode::MalformedBlock,
                    "invalid additional-info signature; skipped the remaining "
                    "bytes of the block",
                    cursor.offset(), path);
            }
            cursor.skip(cursor.remaining(), "trailing tagged block bytes");
            break;
        }

        AdditionalInfo info;
        info.offset = cursor.offset();
        info.signature = cursor.fourcc("additional-info signature");
        info.key = cursor.fourcc("additional-info key");
        // 64-bit lengths are used by PSB for the keys Adobe lists, matching
        // the 8B64 convention; other blocks keep a 32-bit length.
        const bool wideLength = header.isPsb() && isBigKey(info.key);
        const std::uint64_t length =
            wideLength ? cursor.u64("additional-info length")
                       : cursor.u32("additional-info length");
        if (length > cursor.remaining()) {
            throw ParseError(ErrorCode::Truncated,
                             "additional-info block claims " +
                                 std::to_string(length) + " bytes, only " +
                                 std::to_string(cursor.remaining()) +
                                 " remain",
                             info.offset);
        }
        info.dataOffset = cursor.offset();
        const auto data = cursor.bytes(length, "additional-info data");
        info.data.assign(data.begin(), data.end());
        out.push_back(std::move(info));

        if (global) {
            const std::size_t padding =
                static_cast<std::size_t>((4U - (length % 4U)) % 4U);
            if (cursor.remaining() < padding) {
                throw ParseError(ErrorCode::Truncated,
                                 "global additional-info padding is truncated",
                                 cursor.offset());
            }
            cursor.skip(padding, "global additional-info padding");
        } else if ((length % 2U) != 0U && !cursor.empty()) {
            // The format pads layer additional-info blocks to an even size.
            // Some writers omit the pad, so accept a following signature in
            // place of a pad byte.
            const auto next = cursor.peekFourcc();
            if (byteToU8(cursor.current()[0]) == 0U) {
                cursor.skip(1, "layer additional-info padding");
            } else if (!isTagSignature(next)) {
                diagnostics.add(Severity::Warning,
                                DiagnosticCode::InvalidValue,
                                "non-zero padding after an odd-length "
                                "additional-info block",
                                cursor.offset(), path);
                cursor.skip(1, "layer additional-info padding");
            }
        }
    }
    (void)offset;
}

[[nodiscard]] Mask readMask(Cursor& extra, std::uint64_t maskLength,
                            bool hasRealMaskChannel, Diagnostics& diagnostics,
                            const std::string& path) {
    if (maskLength < 18U) {
        throw ParseError(ErrorCode::Malformed,
                         "layer mask block is shorter than 18 bytes",
                         extra.offset());
    }
    Cursor maskCursor = extra.sub(static_cast<std::size_t>(maskLength),
                                  "layer mask data");
    Mask mask;
    mask.rect.top = maskCursor.i32("mask top");
    mask.rect.left = maskCursor.i32("mask left");
    mask.rect.bottom = maskCursor.i32("mask bottom");
    mask.rect.right = maskCursor.i32("mask right");
    if (mask.rect.width() < 0 || mask.rect.height() < 0) {
        throw ParseError(ErrorCode::Malformed,
                         "layer mask rectangle has negative dimensions",
                         maskCursor.offset());
    }
    mask.defaultColor = maskCursor.u8("mask default color");
    mask.flags = maskCursor.u8("mask flags");
    if (hasRealMaskChannel && maskLength >= 36U) {
        mask.hasReal = true;
        mask.realFlags = maskCursor.u8("real mask flags");
        mask.realUserBackground = maskCursor.u8("real mask background");
        mask.realRect.top = maskCursor.i32("real mask top");
        mask.realRect.left = maskCursor.i32("real mask left");
        mask.realRect.bottom = maskCursor.i32("real mask bottom");
        mask.realRect.right = maskCursor.i32("real mask right");
        if (mask.realRect.width() < 0 || mask.realRect.height() < 0) {
            throw ParseError(ErrorCode::Malformed,
                             "real mask rectangle has negative dimensions",
                             maskCursor.offset());
        }
    }
    if (!maskCursor.empty()) {
        const auto rest = maskCursor.bytes(maskCursor.remaining(),
                                           "mask parameter data");
        mask.extra.assign(rest.begin(), rest.end());
    }
    if ((mask.flags & 0x10U) != 0U) {
        diagnostics.add(Severity::Warning,
                        DiagnosticCode::UnsupportedMaskParameters,
                        "vector/user mask parameters are preserved as raw "
                        "bytes, not interpreted",
                        maskCursor.offset(), path);
    }
    return mask;
}

[[nodiscard]] RawRecord parseLayerRecord(Cursor& cursor, const Header& header,
                                         Diagnostics& diagnostics,
                                         std::uint32_t index) {
    RawRecord record;
    record.index = index;
    record.recordOffset = cursor.offset();
    record.rect.top = cursor.i32("layer top");
    record.rect.left = cursor.i32("layer left");
    record.rect.bottom = cursor.i32("layer bottom");
    record.rect.right = cursor.i32("layer right");
    if (record.rect.width() < 0 || record.rect.height() < 0 ||
        static_cast<std::uint32_t>(record.rect.width()) > kMaxDimension ||
        static_cast<std::uint32_t>(record.rect.height()) > kMaxDimension) {
        throw ParseError(ErrorCode::Malformed,
                         "layer rectangle is negative or larger than the PSD/PSB "
                         "maximum",
                         record.recordOffset);
    }

    const std::uint16_t channelCount = cursor.u16("layer channel count");
    const std::size_t minimumChannelInfoSize = header.isPsb() ? 10U : 6U;
    if (channelCount >
        cursor.remaining() / minimumChannelInfoSize) {
        throw ParseError(ErrorCode::Truncated,
                         "layer channel table is truncated", cursor.offset());
    }
    record.channelSpecs.reserve(channelCount);
    for (std::uint16_t i = 0; i < channelCount; ++i) {
        ChannelSpec spec;
        spec.id = cursor.i16("layer channel id");
        spec.length = readLength(cursor, header.isPsb(), "layer channel length");
        record.channelSpecs.push_back(spec);
    }

    const auto blendSignature = cursor.fourcc("blend mode signature");
    if (!fourccEquals(blendSignature, "8BIM")) {
        throw ParseError(ErrorCode::Malformed,
                         "layer blend mode signature is not 8BIM",
                         cursor.offset() - 4U);
    }
    record.blendMode = cursor.fourcc("blend mode key");
    record.opacity = cursor.u8("layer opacity");
    record.clipping = cursor.u8("layer clipping");
    record.flags = cursor.u8("layer flags");
    (void)cursor.u8("layer filler");

    const std::uint32_t extraLength = cursor.u32("layer extra data length");
    Cursor extra = cursor.sub(extraLength, "layer extra data");
    const std::string path = layerPath(index, record.unicodeName, record.name);

    const std::uint32_t maskLength = extra.u32("layer mask length");
    bool hasRealMaskChannel = false;
    for (const auto& spec : record.channelSpecs) {
        if (spec.id == -3) {
            hasRealMaskChannel = true;
        }
    }
    if (maskLength != 0U) {
        record.mask = readMask(extra, maskLength, hasRealMaskChannel,
                               diagnostics, path);
    }

    const std::uint32_t blendingLength =
        extra.u32("layer blending ranges length");
    {
        Cursor blending =
            extra.sub(blendingLength, "layer blending ranges data");
        record.blendingRanges.assign(blending.current(),
                                     blending.current() + blending.remaining());
    }

    record.name = readPascalName(extra, 4U, extra.offset(), path);
    readTaggedBlocks(extra, header, false, record.tags, diagnostics,
                     extra.offset(), path);
    if (!extra.empty()) {
        if (extra.remaining() <= 3U) {
            extra.skip(extra.remaining(), "layer extra padding");
        } else {
            diagnostics.add(Severity::Warning, DiagnosticCode::TrailingBytes,
                            "trailing bytes at the end of a layer record",
                            extra.offset(), path);
            extra.skip(extra.remaining(), "layer extra trailing bytes");
        }
    }

    readSemantics(record, diagnostics);
    return record;
}

[[nodiscard]] FlatLayerInfo parseLayerInfo(Cursor& outer,
                                           const Header& header,
                                           Diagnostics& diagnostics,
                                           bool withLengthPrefix) {
    FlatLayerInfo info;
    Cursor body;
    if (withLengthPrefix) {
        const std::uint64_t length =
            readLength(outer, header.isPsb(), "layer info length");
        info.present = length != 0U;
        body = outer.sub(static_cast<std::size_t>(length), "layer info");
        if (length == 0U) {
            return info;
        }
    } else {
        // Lr16/Lr32 tagged blocks carry the LayerInfo body without the
        // outer length field.
        body = outer;
        outer.skip(outer.remaining(), "layer info block");
        info.present = body.remaining() != 0U;
        if (body.empty()) {
            return info;
        }
    }
    if (body.remaining() < 2U) {
        throw ParseError(ErrorCode::Malformed, "layer info is too short",
                         body.offset());
    }
    info.count = body.i16("layer count");
    const std::int64_t count = info.count;
    const std::uint64_t layerCount =
        count < 0 ? static_cast<std::uint64_t>(-count)
                  : static_cast<std::uint64_t>(count);
    const std::uint64_t minimumRecordSize = 18U;
    const std::uint64_t maxRecords =
        static_cast<std::uint64_t>(body.remaining()) / minimumRecordSize + 1U;
    info.records.reserve(static_cast<std::size_t>(
        std::min<std::uint64_t>(layerCount, maxRecords)));
    for (std::uint64_t i = 0; i < layerCount; ++i) {
        info.records.push_back(parseLayerRecord(
            body, header, diagnostics, static_cast<std::uint32_t>(i)));
    }

    for (auto& record : info.records) {
        record.blobs.reserve(record.channelSpecs.size());
        for (const auto& spec : record.channelSpecs) {
            if (spec.length > body.remaining()) {
                throw ParseError(
                    ErrorCode::Truncated,
                    "layer channel data claims " + std::to_string(spec.length) +
                        " bytes, only " + std::to_string(body.remaining()) +
                        " remain in the layer info section",
                    body.offset());
            }
            Cursor channel = body.sub(static_cast<std::size_t>(spec.length),
                                      "layer channel data");
            if (spec.length < 2U) {
                throw ParseError(
                    ErrorCode::Truncated,
                    "layer channel data is shorter than the compression field",
                    channel.offset());
            }
            ChannelBlob blob;
            blob.id = spec.id;
            blob.length = spec.length;
            blob.offset = channel.offset();
            blob.compression = channel.u16("layer channel compression");
            blob.payloadOffset = channel.offset();
            blob.payload = channel.bytes(channel.remaining(),
                                         "layer channel payload");
            record.blobs.push_back(blob);
        }
    }

    if (!body.empty()) {
        bool allZero = true;
        for (std::size_t i = 0; i < body.remaining(); ++i) {
            if (byteToU8(body.current()[i]) != 0U) {
                allZero = false;
                break;
            }
        }
        if (!allZero || body.remaining() > 3U) {
            diagnostics.add(Severity::Warning, DiagnosticCode::TrailingBytes,
                            "unparsed bytes at the end of the layer info "
                            "section",
                            body.offset());
        }
        body.skip(body.remaining(), "layer info trailing bytes");
    }
    return info;
}

struct Dimensions {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

void validateModeDepth(const Header& header) {
    if (!isKnownColorMode(header.colorMode)) {
        throw ParseError(ErrorCode::UnsupportedFeature,
                         "unknown color mode " +
                             std::to_string(header.colorMode) +
                             " (the PSD specification defines 0 = bitmap, "
                             "1 = grayscale, 2 = indexed, 3 = RGB, 4 = CMYK, "
                             "7 = multichannel, 8 = duotone, 9 = Lab)",
                         24);
    }
    if (!colorModeAllowsDepth(header.mode(), header.depth)) {
        const std::string modeName = colorModeName(header.mode());
        std::string detail;
        if (header.mode() == ColorMode::Bitmap) {
            detail =
                "bitmap documents store one bit per sample, so the header "
                "must declare depth 1";
        } else if (header.mode() == ColorMode::Indexed) {
            detail =
                "indexed documents store one-byte palette indices, so the "
                "header must declare depth 8";
        } else {
            detail = "the mode reads 8-, 16-, and 32-bit samples";
        }
        throw ParseError(ErrorCode::InvalidHeader,
                         "color mode '" + modeName + "' cannot use depth " +
                             std::to_string(header.depth) + ": " + detail,
                         22);
    }
}

[[nodiscard]] Dimensions channelDimensions(const RawRecord& record,
                                           std::int16_t channelId) {
    if (channelId == -2) {
        if (record.mask.has_value()) {
            const Rect& rect = record.mask->rect;
            if (rect.width() > 0 && rect.height() > 0) {
                return {static_cast<std::uint32_t>(rect.width()),
                        static_cast<std::uint32_t>(rect.height())};
            }
        }
        return {};
    }
    if (channelId == -3) {
        if (record.mask.has_value() && record.mask->hasReal) {
            const Rect& rect = record.mask->realRect;
            if (rect.width() > 0 && rect.height() > 0) {
                return {static_cast<std::uint32_t>(rect.width()),
                        static_cast<std::uint32_t>(rect.height())};
            }
        }
        return {};
    }
    if (record.rect.width() > 0 && record.rect.height() > 0) {
        return {static_cast<std::uint32_t>(record.rect.width()),
                static_cast<std::uint32_t>(record.rect.height())};
    }
    return {};
}

[[nodiscard]] std::shared_ptr<const ChannelData>
makeChannelData(std::uint32_t width, std::uint32_t height,
                std::uint16_t depth, std::vector<std::byte> bytes) {
    auto data = std::make_shared<ChannelData>();
    data->width = width;
    data->height = height;
    data->depth = depth;
    data->bytes = std::move(bytes);
    return data;
}

/// Decode one channel payload. `compression` must be supported for `depth`;
/// callers check that first so an unsupported combination can be reported as a
/// diagnostic or an error instead of reaching a codec that has no layout for
/// it. RAW, RLE, and the two ZIP codes share this function so an eager read and
/// a lazy decode cannot diverge.
[[nodiscard]] std::vector<std::byte> decodePayload(
    std::span<const std::byte> payload, std::uint16_t compression,
    std::uint32_t width, std::uint32_t height, std::uint16_t depth,
    bool isPsb, std::uint64_t offset, bool* trailing) {
    switch (compression) {
        case 0U:
            return detail::decodeRawChannel(payload, width, height, depth,
                                            offset, trailing);
        case 1U:
            return detail::decodeRleChannel(payload, width, height, depth,
                                            isPsb, offset, trailing);
        case 2U:
        case 3U:
#if PSD_CORE_HAS_ZIP
            return detail::decodeZipChannel(payload, width, height, depth,
                                            compression == 3U, offset,
                                            trailing);
#else
            throwZipNotBuilt(compression, offset);
#endif
        default:
            throw ParseError(ErrorCode::UnsupportedFeature,
                             "unsupported channel compression code " +
                                 std::to_string(compression),
                             offset);
    }
}

/// Decode one layer/mask/group-section channel from its recorded span.
/// The caller supplies the budget so Reader::decodeLayer can charge several
/// channels against one limit. Errors are returned, not thrown; the public
/// entry points catch ParseError from the codecs and budget.
[[nodiscard]] Result<std::shared_ptr<const ChannelData>>
decodeLayerChannelSpan(std::span<const std::byte> bytes,
                       const Channel& channel, bool isPsb, Budget& budget,
                       const std::string& scope) {
    if (channel.data != nullptr) {
        return channel.data;
    }
    if (channel.dataOffset == 0U || channel.dataLength < 2U) {
        return Status::failure(
            ErrorCode::Malformed,
            "channel " + std::to_string(channel.id) +
                " has no recorded payload span; only channels produced by "
                "psd::read() or psd::Reader::open() can be decoded",
            0);
    }
    const std::uint64_t payloadLength = channel.dataLength - 2U;
    if (!spanInside(bytes, channel.dataOffset, payloadLength)) {
        return Status::failure(
            ErrorCode::Truncated,
            "channel " + std::to_string(channel.id) + " payload (" +
                std::to_string(payloadLength) + " bytes at " +
                std::to_string(channel.dataOffset) + ") is outside the " +
                std::to_string(bytes.size()) + "-byte buffer",
            channel.dataOffset);
    }
    if (!detail::channelCompressionSupported(channel.depth,
                                             channel.compression)) {
        return Status::failure(
            ErrorCode::UnsupportedFeature,
            "channel " + std::to_string(channel.id) + " uses " +
                compressionName(
                    static_cast<Compression>(channel.compression)) +
                " compression, which is not defined for " +
                std::to_string(channel.depth) +
                "-bit samples (raw and RLE are defined for 1-bit data; "
                "8/16/32-bit data also use ZIP and ZIP with prediction)",
            channel.dataOffset);
    }
#if !PSD_CORE_HAS_ZIP
    if (channel.compression == 2U || channel.compression == 3U) {
        const ParseError error =
            zipNotBuiltError(channel.compression, channel.dataOffset);
        return Status::failure(error.code(), error.what(), error.offset());
    }
#endif
    const std::uint64_t expected = detail::decodedChannelBytes(
        channel.width, channel.height, channel.depth, channel.dataOffset);
    budget.charge(expected, channel.dataOffset, scope);
    const auto payload = bytes.subspan(
        static_cast<std::size_t>(channel.dataOffset),
        static_cast<std::size_t>(payloadLength));
    bool trailing = false;
    std::vector<std::byte> samples =
        decodePayload(payload, channel.compression, channel.width,
                      channel.height, channel.depth, isPsb,
                      channel.dataOffset, &trailing);
    return makeChannelData(channel.width, channel.height, channel.depth,
                           std::move(samples));
}

void decodeLayerChannels(FlatLayerInfo& info, const Header& header,
                         const ReadOptions& options, Budget& budget,
                         Diagnostics& diagnostics) {
    for (auto& record : info.records) {
        const std::string path =
            layerPath(record.index, record.unicodeName, record.name);
        record.channels.reserve(record.blobs.size());
        for (const auto& blob : record.blobs) {
            Channel channel;
            channel.id = blob.id;
            channel.compression = blob.compression;
            channel.depth = header.depth;
            channel.dataLength = blob.length;
            const Dimensions dimensions = channelDimensions(record, blob.id);
            channel.dataOffset = blob.payloadOffset;
            channel.width = dimensions.width;
            channel.height = dimensions.height;
            if (options.decodeChannels) {
                if (!detail::channelCompressionSupported(header.depth,
                                                         blob.compression)) {
                    diagnostics.add(
                        Severity::Warning,
                        DiagnosticCode::UnsupportedCompression,
                        std::string("layer channel ") +
                            std::to_string(blob.id) + " uses " +
                            compressionName(
                                static_cast<Compression>(blob.compression)) +
                            " compression, which this release does not decode "
                            "(" +
                            std::string(supportedCompressionText()) + ")",
                        blob.offset, path);
                } else if (!options.lazyChannels) {
                    const std::uint64_t expected = detail::decodedChannelBytes(
                        dimensions.width, dimensions.height, header.depth,
                        blob.offset);
#if !PSD_CORE_HAS_ZIP
                    // Report the missing build feature before the memory
                    // budget can mask it with a different failure.
                    if (blob.compression == 2U || blob.compression == 3U) {
                        throwZipNotBuilt(blob.compression,
                                         blob.payloadOffset);
                    }
#endif
                    budget.charge(expected, blob.offset, path);
                    bool trailing = false;
                    std::vector<std::byte> bytes = decodePayload(
                        blob.payload, blob.compression, dimensions.width,
                        dimensions.height, header.depth, header.isPsb(),
                        blob.payloadOffset, &trailing);
                    if (trailing) {
                        diagnostics.add(
                            Severity::Warning, DiagnosticCode::TrailingBytes,
                            "trailing bytes after a decoded layer channel",
                            blob.payloadOffset, path);
                    }
                    channel.data = makeChannelData(
                        dimensions.width, dimensions.height, header.depth,
                        std::move(bytes));
                }
            }
            record.channels.push_back(std::move(channel));
        }
    }
}

[[nodiscard]] Layer makeLayer(RawRecord& record) {
    Layer layer;
    layer.psdId = record.layerId;
    layer.name = std::move(record.name);
    layer.unicodeName = std::move(record.unicodeName);
    layer.rect = record.rect;
    layer.kind = record.kind;
    layer.channels = std::move(record.channels);
    layer.mask = std::move(record.mask);
    layer.blendMode = record.blendMode;
    layer.opacity = record.opacity;
    layer.fillOpacity = record.fillOpacity;
    layer.clipping = record.clipping;
    layer.flags = record.flags;
    layer.blendingRanges = std::move(record.blendingRanges);
    layer.additionalInfo = std::move(record.tags);
    layer.serializedIndex = static_cast<std::int32_t>(record.index);
    layer.divider = record.divider;
    return layer;
}

[[nodiscard]] GroupSection makeGroupSection(RawRecord& record) {
    GroupSection section;
    section.rect = record.rect;
    section.name = std::move(record.name);
    section.unicodeName = std::move(record.unicodeName);
    section.channels = std::move(record.channels);
    section.mask = std::move(record.mask);
    section.blendMode = record.blendMode;
    section.opacity = record.opacity;
    section.fillOpacity = record.fillOpacity;
    section.clipping = record.clipping;
    section.flags = record.flags;
    section.blendingRanges = std::move(record.blendingRanges);
    section.additionalInfo = std::move(record.tags);
    section.serializedIndex = static_cast<std::int32_t>(record.index);
    return section;
}

void mergeGroupRecord(Layer& group, RawRecord& record) {
    if (!record.name.empty()) {
        group.name = std::move(record.name);
    }
    if (!record.unicodeName.empty()) {
        group.unicodeName = std::move(record.unicodeName);
    } else if (group.unicodeName.empty()) {
        group.unicodeName.clear();
    }
    if (record.layerId >= 0) {
        group.psdId = record.layerId;
    }
    // The group's Layer is the closing record (serializedIndex points at it),
    // so its rectangle is the closing record's. The opening bounding record's
    // rectangle stays in groupSection; keeping both makes the two records
    // round-trip exactly instead of dropping the closing rectangle.
    group.rect = record.rect;
    group.kind = LayerKind::Group;
    group.blendMode = record.blendMode;
    group.opacity = record.opacity;
    group.fillOpacity = record.fillOpacity;
    group.clipping = record.clipping;
    group.flags = record.flags;
    group.channels = std::move(record.channels);
    group.mask = std::move(record.mask);
    group.blendingRanges = std::move(record.blendingRanges);
    group.additionalInfo = std::move(record.tags);
    group.serializedIndex = static_cast<std::int32_t>(record.index);
    group.divider = record.divider;
}

struct Node {
    std::unique_ptr<Layer> layer;
    std::vector<std::unique_ptr<Node>> children;
};

[[nodiscard]] Layer takeNode(Node& node) {
    Layer layer = std::move(*node.layer);
    layer.children.reserve(node.children.size());
    for (auto& child : node.children) {
        layer.children.push_back(takeNode(*child));
    }
    return layer;
}

[[nodiscard]] std::vector<Layer> buildLayerTree(FlatLayerInfo& info,
                                                Diagnostics& diagnostics) {
    Node root;
    std::vector<Node*> stack;
    stack.push_back(&root);

    // A flat record list can describe arbitrarily deep groups. The deepest
    // open group is at stack.size()-1. Once that reaches kMaxLayerDepth, any
    // child record would create depth kMaxLayerDepth+1, so records are
    // flattened as siblings at the enclosing level instead. This keeps
    // recursive tree conversion, Layer destruction, and the writer depth
    // check inside the same bound. Names, channels, and masks are retained;
    // only the nesting of the excess records is dropped.
    std::vector<Node*> overflowGroups;
    std::size_t flattenedGroups = 0;
    std::size_t flattenedRecords = 0;
    const auto atDepthLimit = [&stack] {
        return stack.size() - 1U >= kMaxLayerDepth;
    };
    const auto flattenTarget = [&stack, &root]() -> Node* {
        return stack.size() >= 2U ? stack[stack.size() - 2U] : &root;
    };

    for (auto& record : info.records) {
        const bool closesGroup = record.divider == SectionDivider::OpenFolder ||
                                 record.divider == SectionDivider::ClosedFolder;
        if (record.divider == SectionDivider::Bounding) {
            auto node = std::make_unique<Node>();
            node->layer = std::make_unique<Layer>();
            node->layer->kind = LayerKind::Group;
            node->layer->rect = record.rect;
            node->layer->serializedIndex =
                static_cast<std::int32_t>(record.index);
            node->layer->divider = SectionDivider::Bounding;
            node->layer->groupSection = makeGroupSection(record);
            Node* child = node.get();
            if (atDepthLimit()) {
                flattenTarget()->children.push_back(std::move(node));
                overflowGroups.push_back(child);
                ++flattenedGroups;
            } else {
                stack.back()->children.push_back(std::move(node));
                stack.push_back(child);
            }
            continue;
        }
        if (closesGroup && !overflowGroups.empty()) {
            Node* node = overflowGroups.back();
            mergeGroupRecord(*node->layer, record);
            overflowGroups.pop_back();
            continue;
        }
        if (closesGroup && stack.size() > 1U) {
            Node* node = stack.back();
            mergeGroupRecord(*node->layer, record);
            stack.pop_back();
            continue;
        }
        if (closesGroup) {
            diagnostics.add(
                Severity::Warning, DiagnosticCode::LayerStructureRepaired,
                "section divider closes a group that was never opened; the "
                "record is kept as a group leaf",
                record.recordOffset,
                layerPath(record.index, record.unicodeName, record.name));
        }
        auto node = std::make_unique<Node>();
        node->layer = std::make_unique<Layer>(makeLayer(record));
        if (atDepthLimit()) {
            flattenTarget()->children.push_back(std::move(node));
            ++flattenedRecords;
        } else {
            stack.back()->children.push_back(std::move(node));
        }
    }

    if (flattenedGroups != 0U || flattenedRecords != 0U) {
        diagnostics.add(
            Severity::Warning, DiagnosticCode::LayerStructureRepaired,
            std::to_string(flattenedGroups) + " group(s) and " +
                std::to_string(flattenedRecords) +
                " other record(s) nested deeper than " +
                std::to_string(kMaxLayerDepth) +
                " level(s) were flattened at the enclosing level");
    }
    if (stack.size() > 1U) {
        diagnostics.add(
            Severity::Warning, DiagnosticCode::LayerStructureRepaired,
            std::to_string(stack.size() - 1U) +
                " group(s) were not closed by a section divider; the tree was "
                "kept with their existing children");
    }
    if (!overflowGroups.empty()) {
        diagnostics.add(
            Severity::Warning, DiagnosticCode::LayerStructureRepaired,
            std::to_string(overflowGroups.size()) +
                " flattened group(s) were not closed by a section divider");
    }

    std::vector<Layer> layers;
    layers.reserve(root.children.size());
    for (auto& child : root.children) {
        layers.push_back(takeNode(*child));
    }
    return layers;
}

void parseResolution(const ResourceBlock& block, Document& document) {
    if (block.data.size() < 16U) {
        document.diagnostics.add(Severity::Warning,
                                 DiagnosticCode::MalformedBlock,
                                 "resolution resource is shorter than 16 bytes",
                                 0);
        return;
    }
    Cursor cursor(std::span<const std::byte>(block.data));
    const std::int32_t horizontal = cursor.i32("horizontal resolution");
    const std::uint16_t horizontalUnit = cursor.u16("horizontal unit");
    const std::uint16_t widthUnit = cursor.u16("width unit");
    const std::int32_t vertical = cursor.i32("vertical resolution");
    const std::uint16_t verticalUnit = cursor.u16("vertical unit");
    const std::uint16_t heightUnit = cursor.u16("height unit");
    Resolution resolution;
    resolution.horizontal = static_cast<double>(horizontal) / 65536.0;
    resolution.vertical = static_cast<double>(vertical) / 65536.0;
    resolution.horizontalUnit = horizontalUnit;
    resolution.verticalUnit = verticalUnit;
    resolution.widthUnit = widthUnit;
    resolution.heightUnit = heightUnit;
    document.resolution = resolution;
}

void parseResources(Cursor& cursor, Document& document) {
    const std::uint32_t length = cursor.u32("image resources length");
    Cursor section = cursor.sub(length, "image resources");
    while (!section.empty()) {
        if (section.remaining() < 8U) {
            if (section.remaining() <= 3U) {
                section.skip(section.remaining(), "resource padding");
                break;
            }
            document.diagnostics.add(
                Severity::Warning, DiagnosticCode::TrailingBytes,
                "trailing bytes at the end of the image resources section",
                section.offset());
            section.skip(section.remaining(), "resource trailing bytes");
            break;
        }
        const auto peek = section.peekFourcc();
        if (!isResourceSignature(peek)) {
            bool allZero = true;
            for (std::size_t i = 0; i < section.remaining(); ++i) {
                if (byteToU8(section.current()[i]) != 0U) {
                    allZero = false;
                    break;
                }
            }
            if (!allZero) {
                document.diagnostics.add(
                    Severity::Warning, DiagnosticCode::MalformedBlock,
                    "invalid image resource signature; skipped the rest of the "
                    "resources section",
                    section.offset());
            }
            section.skip(section.remaining(), "resource trailing bytes");
            break;
        }
        ResourceBlock block;
        block.signature = section.fourcc("resource signature");
        block.id = section.u16("resource id");
        block.name =
            readPascalName(section, 2U, section.offset(), "image resource");
        const std::uint32_t dataLength = section.u32("resource data length");
        if (dataLength > section.remaining()) {
            throw ParseError(ErrorCode::Truncated,
                             "image resource claims " +
                                 std::to_string(dataLength) + " bytes, only " +
                                 std::to_string(section.remaining()) +
                                 " remain",
                             section.offset());
        }
        const auto data = section.bytes(dataLength, "resource data");
        block.data.assign(data.begin(), data.end());
        if ((dataLength % 2U) != 0U) {
            section.skip(1, "resource data padding");
        }
        if (block.id == 1005U) {
            parseResolution(block, document);
        }
        document.imageResources.push_back(std::move(block));
    }
}

[[nodiscard]] std::shared_ptr<ImageData>
parseComposite(Cursor& cursor, const Header& header,
               const ReadOptions& options, Budget& budget,
               Diagnostics& diagnostics, LazyContext* lazyContext) {
    if (!options.decodeComposite) {
        return nullptr;
    }
    if (cursor.empty()) {
        diagnostics.add(Severity::Info, DiagnosticCode::MissingComposite,
                        "file has no merged image data section");
        return nullptr;
    }
    if (cursor.remaining() < 2U) {
        diagnostics.add(Severity::Warning, DiagnosticCode::MissingComposite,
                        "merged image data section is truncated; composite "
                        "was not decoded",
                        cursor.offset());
        cursor.skip(cursor.remaining(), "truncated composite");
        return nullptr;
    }

    const std::uint64_t startOffset = cursor.offset();
    const std::uint16_t compression = cursor.u16("image data compression");
    const std::uint64_t payloadOffset = cursor.offset();
    const std::uint64_t payloadLength = cursor.remaining();
    if (lazyContext != nullptr) {
        lazyContext->hasComposite = true;
        lazyContext->compositePayloadOffset = payloadOffset;
        lazyContext->compositePayloadLength = payloadLength;
    }
    auto image = std::make_shared<ImageData>();
    image->compression = compression;
    const auto ids = psd::compositeChannelIds(header);
    image->channels.reserve(ids.size());
    for (const std::int16_t id : ids) {
        Channel channel;
        channel.id = id;
        channel.compression = compression;
        channel.depth = header.depth;
        channel.width = header.width;
        channel.height = header.height;
        // Raw and RLE planes get their per-plane offset below; a ZIP stream
        // starts here for every plane. Unsupported compression keeps this
        // offset so the span is still introspectable.
        channel.dataOffset = payloadOffset;
        image->channels.push_back(channel);
    }

    const std::uint64_t planeBytes = detail::decodedChannelBytes(
        header.width, header.height, header.depth, startOffset);
    const std::uint64_t storedPlaneBytes = detail::storedChannelBytes(
        header.width, header.height, header.depth, startOffset);

    if (!detail::channelCompressionSupported(header.depth, compression)) {
        for (const auto& channel : image->channels) {
            diagnostics.add(
                Severity::Warning, DiagnosticCode::UnsupportedCompression,
                std::string("merged composite channel ") +
                    std::to_string(channel.id) + " uses " +
                    compressionName(static_cast<Compression>(compression)) +
                    " compression, which is not defined for " +
                    std::to_string(header.depth) +
                    "-bit samples (raw, RLE, ZIP, and ZIP with prediction are "
                    "supported for 8/16/32-bit data; raw and RLE for 1-bit "
                    "data)",
                startOffset);
        }
        cursor.skip(cursor.remaining(), "undecoded composite data");
    } else if (options.lazyChannels) {
        if (compression == 0U) {
            // One stored plane per channel, back to back.
            std::uint64_t planeOffset = payloadOffset;
            for (auto& channel : image->channels) {
                channel.dataOffset = planeOffset;
                planeOffset += storedPlaneBytes;
            }
            const std::uint64_t total = checkedMul(
                storedPlaneBytes, image->channels.size(), startOffset,
                "merged raw composite size");
            if (total <= cursor.remaining()) {
                cursor.skip(static_cast<std::size_t>(total),
                            "merged raw composite");
            } else {
                // A later decode reports the missing data; the structure is
                // still valid and no partial pixels were produced here.
                cursor.skip(cursor.remaining(),
                            "truncated merged raw composite");
            }
        } else if (compression == 1U) {
            // The row-count table is shared by all planes; scan it to record
            // where this plane's row data starts. Only the table is walked,
            // not the row data, so a lazy read stays proportional to the
            // stored row counts rather than the pixels.
            const std::uint64_t rows = checkedMul(
                header.height, header.channels, startOffset,
                "merged RLE row count");
            const std::uint64_t countEntrySize = header.isPsb() ? 4U : 2U;
            const std::uint64_t tableBytes = checkedMul(
                rows, countEntrySize, startOffset,
                "merged RLE row-count table size");
            if (tableBytes <= cursor.remaining()) {
                Cursor table = cursor.sub(
                    static_cast<std::size_t>(tableBytes),
                    "merged RLE row-count table");
                std::uint64_t dataOffset = cursor.offset();
                for (auto& channel : image->channels) {
                    channel.dataOffset = dataOffset;
                    std::uint64_t rowBytes = 0;
                    for (std::uint32_t row = 0; row < header.height; ++row) {
                        rowBytes += header.isPsb()
                                        ? table.u32("RLE row count")
                                        : table.u16("RLE row count");
                    }
                    dataOffset += rowBytes;
                }
                const std::uint64_t rowDataBytes =
                    dataOffset - cursor.offset();
                if (rowDataBytes <= cursor.remaining()) {
                    cursor.skip(static_cast<std::size_t>(rowDataBytes),
                                "merged RLE row data");
                } else {
                    cursor.skip(cursor.remaining(),
                                "truncated merged RLE row data");
                }
            } else {
                // Leave every plane's data past the truncated table so a
                // decode fails cleanly instead of reading counts as rows.
                const std::uint64_t dataOffset = payloadOffset + tableBytes;
                for (auto& channel : image->channels) {
                    channel.dataOffset = dataOffset;
                }
                cursor.skip(cursor.remaining(),
                            "truncated merged RLE row-count table");
            }
        } else {
            // ZIP (2) and ZIP with prediction (3). The merged section is one
            // stream for all planes (or one stream per plane); a single
            // plane cannot be inflated without walking the stream. Keep the
            // shared span and let the decode call inflate under its budget.
            // A plain lazy read() has no composite decode entry point, but
            // the structure and spans are still exposed.
            cursor.skip(cursor.remaining(), "deferred merged ZIP data");
            return image;
        }
    } else if (compression == 0U) {
        for (std::size_t i = 0; i < image->channels.size(); ++i) {
            Channel& channel = image->channels[i];
            const std::string scope = "composite channel " +
                                      std::to_string(channel.id);
            budget.charge(planeBytes, cursor.offset(), scope);
            if (cursor.remaining() < storedPlaneBytes) {
                throw ParseError(
                    ErrorCode::Truncated,
                    "merged image data ends inside channel " +
                        std::to_string(channel.id) + " (" +
                        std::to_string(cursor.remaining()) + " bytes available, " +
                        std::to_string(storedPlaneBytes) + " needed)",
                    cursor.offset());
            }
            channel.dataOffset = cursor.offset();
            const auto payload =
                cursor.bytes(static_cast<std::size_t>(storedPlaneBytes),
                             "merged raw channel");
            channel.data = makeChannelData(
                header.width, header.height, header.depth,
                detail::decodeRawChannel(payload, header.width, header.height,
                                         header.depth, channel.dataOffset,
                                         nullptr));
        }
    } else if (compression == 1U) {
        const std::uint64_t rows =
            checkedMul(header.height, header.channels, startOffset,
                       "merged RLE row count");
        const std::uint64_t countEntrySize = header.isPsb() ? 4U : 2U;
        if (rows > cursor.remaining() / countEntrySize) {
            throw ParseError(ErrorCode::Truncated,
                             "merged RLE row-count table is truncated",
                             cursor.offset());
        }
        budget.charge(rows * countEntrySize, cursor.offset(),
                      "merged RLE row-count table");
        const auto allCounts = detail::readRleCounts(
            cursor, static_cast<std::uint32_t>(rows), header.isPsb(),
            startOffset);
        std::size_t countOffset = 0;
        for (auto& channel : image->channels) {
            const std::string scope =
                "composite channel " + std::to_string(channel.id);
            budget.charge(planeBytes, cursor.offset(), scope);
            const std::span<const std::uint32_t> counts(
                allCounts.data() + countOffset, header.height);
            countOffset += header.height;
            channel.dataOffset = cursor.offset();
            // The row-data cursor is shared by every channel, so "unconsumed"
            // here is the next channel's data, not trailing bytes.
            auto bytes = detail::decodeRleRows(
                cursor, counts, header.width, header.depth, channel.dataOffset,
                nullptr);
            if (header.depth == 1U) {
                bytes = detail::unpackBits1(bytes, header.width, header.height,
                                            channel.dataOffset);
            }
            channel.data = makeChannelData(
                header.width, header.height, header.depth, std::move(bytes));
        }
    } else if (compression == 2U || compression == 3U) {
#if PSD_CORE_HAS_ZIP
        const std::uint64_t compositeBytes =
            checkedMul(planeBytes, header.channels, startOffset,
                       "merged composite size");
        budget.charge(compositeBytes, cursor.offset(), "merged composite");
        const std::span<const std::byte> payload(cursor.current(),
                                                 cursor.remaining());
        std::size_t consumed = 0;
        std::vector<std::byte> bytes = detail::decodeZipComposite(
            payload, header.width, header.height, header.depth,
            header.channels, compression == 3U, cursor.offset(), &consumed);
        if (bytes.size() != compositeBytes) {
            throw ParseError(ErrorCode::Malformed,
                             "merged composite ZIP decode produced " +
                                 std::to_string(bytes.size()) + " bytes, "
                                 "expected " +
                                 std::to_string(compositeBytes),
                             cursor.offset());
        }
        cursor.skip(consumed, "merged composite ZIP data");
        const auto planeSize = static_cast<std::size_t>(planeBytes);
        for (std::size_t i = 0; i < image->channels.size(); ++i) {
            const auto begin = static_cast<std::ptrdiff_t>(i * planeSize);
            const auto end =
                static_cast<std::ptrdiff_t>((i + 1U) * planeSize);
            std::vector<std::byte> plane(bytes.begin() + begin,
                                         bytes.begin() + end);
            image->channels[i].data = makeChannelData(
                header.width, header.height, header.depth, std::move(plane));
        }
#else
        throwZipNotBuilt(compression, startOffset);
#endif
    } else {
        for (const auto& channel : image->channels) {
            diagnostics.add(
                Severity::Warning, DiagnosticCode::UnsupportedCompression,
                std::string("merged composite channel ") +
                    std::to_string(channel.id) + " uses " +
                    compressionName(static_cast<Compression>(compression)) +
                    " compression, which this release does not decode (" +
                    std::string(supportedCompressionText()) + ")",
                startOffset);
        }
        cursor.skip(cursor.remaining(), "undecoded composite data");
    }

    if (!cursor.empty()) {
        bool allZero = true;
        for (std::size_t i = 0; i < cursor.remaining(); ++i) {
            if (byteToU8(cursor.current()[i]) != 0U) {
                allZero = false;
                break;
            }
        }
        diagnostics.add(allZero ? Severity::Info : Severity::Warning,
                        DiagnosticCode::TrailingBytes,
                        std::to_string(cursor.remaining()) +
                            (allZero ? " zero padding bytes"
                                     : " unparsed bytes") +
                            " after the merged image data",
                        cursor.offset());
        cursor.skip(cursor.remaining(), "trailing image data");
    }
    return image;
}

void parseLayerAndMask(Cursor& cursor, Document& document,
                       const ReadOptions& options, Budget& budget) {
    const Header& header = document.header;
    const std::uint64_t length =
        readLength(cursor, header.isPsb(), "layer and mask section length");
    if (length == 0U) {
        return;
    }
    Cursor section =
        cursor.sub(static_cast<std::size_t>(length), "layer and mask section");

    FlatLayerInfo mainInfo =
        parseLayerInfo(section, header, document.diagnostics, true);

    if (!section.empty() && !isTagSignature(section.peekFourcc())) {
        const std::uint32_t globalMaskLength =
            section.u32("global layer mask length");
        if (globalMaskLength > section.remaining()) {
            throw ParseError(ErrorCode::Truncated,
                             "global layer mask data is truncated",
                             section.offset());
        }
        const auto globalMask =
            section.bytes(globalMaskLength, "global layer mask data");
        document.globalLayerMaskInfo.assign(globalMask.begin(),
                                            globalMask.end());
    }

    readTaggedBlocks(section, header, true, document.globalAdditionalInfo,
                     document.diagnostics, section.offset(), {});
    if (!section.empty()) {
        document.diagnostics.add(
            Severity::Warning, DiagnosticCode::TrailingBytes,
            "trailing bytes at the end of the layer and mask section",
            section.offset());
        section.skip(section.remaining(), "layer and mask trailing bytes");
    }

    FlatLayerInfo taggedInfo;
    bool haveTaggedInfo = false;
    for (const std::string_view key : {"Lr16", "Lr32"}) {
        for (const auto& tag : document.globalAdditionalInfo) {
            if (!fourccEquals(tag.key, key)) {
                continue;
            }
            Cursor tagCursor(std::span<const std::byte>(tag.data),
                             tag.dataOffset);
            FlatLayerInfo parsed = parseLayerInfo(
                tagCursor, header, document.diagnostics, false);
            if (!tagCursor.empty()) {
                document.diagnostics.add(
                    Severity::Warning, DiagnosticCode::TrailingBytes,
                    "trailing bytes after the " + std::string(key) +
                        " layer info block",
                    tagCursor.offset());
            }
            if (haveTaggedInfo) {
                document.diagnostics.add(
                    Severity::Warning, DiagnosticCode::DuplicateLayerInfo,
                    "both Lr16 and Lr32 layer info blocks are present; the "
                    "first one is used",
                    tag.offset);
            } else {
                taggedInfo = std::move(parsed);
                haveTaggedInfo = true;
            }
            break;
        }
        if (haveTaggedInfo) {
            break;
        }
    }

    FlatLayerInfo* active = haveTaggedInfo ? &taggedInfo : &mainInfo;
    if (haveTaggedInfo && !mainInfo.records.empty()) {
        document.diagnostics.add(
            Severity::Info, DiagnosticCode::DuplicateLayerInfo,
            "layer records exist both in the layer info section and in the "
            "Lr16/Lr32 block; the tagged block is used",
            0);
    }

    // A negative layer count is the second transparency signal. It is only
    // observable when the layer section exists.
    document.mergedTransparency =
        document.mergedTransparency || active->count < 0;

    decodeLayerChannels(*active, header, options, budget,
                        document.diagnostics);
    document.layers = buildLayerTree(*active, document.diagnostics);
}

void reportColorModeData(Document& document, std::uint64_t offset) {
    const std::size_t size = document.colorModeData.size();
    const ColorMode mode = document.header.mode();
    if (mode == ColorMode::Indexed) {
        if (size < 768U) {
            document.diagnostics.add(
                Severity::Warning, DiagnosticCode::InvalidValue,
                "indexed color mode data is " + std::to_string(size) +
                    " bytes; the color table needs 768 (256 red, 256 green, "
                    "256 blue bytes) and the rest of the document is still "
                    "exposed as palette indices",
                offset);
        } else if (size > 768U) {
            document.diagnostics.add(
                Severity::Info, DiagnosticCode::InvalidValue,
                "indexed color mode data is " + std::to_string(size) +
                    " bytes; the " + std::to_string(size - 768U) +
                    " bytes after the 768-byte color table are preserved "
                    "verbatim",
                offset);
        }
        return;
    }
    if (mode == ColorMode::Duotone) {
        // The specification leaves the duotone ink/tone section undocumented.
        // It is kept byte-for-byte and never guessed at; the single grayscale
        // channel is decoded normally.
        document.diagnostics.add(
            Severity::Info, DiagnosticCode::UnsupportedColorMode,
            "duotone ink and tone-curve data (" + std::to_string(size) +
                " bytes) is preserved as raw color mode data and is not "
                "interpreted; the stored channel is the duotone's grayscale "
                "density",
            offset);
        return;
    }
    if (size != 0U && mode != ColorMode::RGB && mode != ColorMode::Grayscale) {
        // RGB and grayscale keep their pre-0.2.0 behavior: a 32-bit document's
        // "hdrt" block, for example, is preserved silently (the depth itself
        // is already reported). The modes added in 0.2.0 explain their color
        // mode data because a caller cannot otherwise know it is opaque.
        document.diagnostics.add(
            Severity::Info, DiagnosticCode::UnsupportedColorMode,
            "color mode data of " + std::to_string(size) +
                " bytes is preserved verbatim and is not interpreted for " +
                std::string(colorModeName(mode)) + " mode",
            offset);
    }
}

[[nodiscard]] Document readDocument(std::span<const std::byte> bytes,
                                    const ReadOptions& options,
                                    LazyContext* lazyContext) {
    Document document;
    Cursor cursor(bytes);
    if (bytes.size() < 26U) {
        throw ParseError(ErrorCode::Truncated,
                         "file is smaller than the 26-byte PSD header",
                         cursor.offset());
    }
    const auto signature = cursor.fourcc("file signature");
    if (!fourccEquals(signature, "8BPS")) {
        throw ParseError(ErrorCode::InvalidSignature,
                         "file signature is not 8BPS", 0);
    }
    const std::uint16_t version = cursor.u16("version");
    if (version != 1U && version != 2U) {
        throw ParseError(ErrorCode::UnsupportedVersion,
                         "unsupported PSD version " + std::to_string(version) +
                             " (expected 1 = PSD or 2 = PSB)",
                         4);
    }
    const auto reserved = cursor.bytes(6, "reserved header bytes");
    for (const std::byte value : reserved) {
        if (byteToU8(value) != 0U) {
            document.diagnostics.add(
                Severity::Warning, DiagnosticCode::InvalidValue,
                "reserved PSD header bytes are not zero", 6);
            break;
        }
    }
    Header header;
    header.version = version;
    header.channels = cursor.u16("channels");
    header.height = cursor.u32("height");
    header.width = cursor.u32("width");
    header.depth = cursor.u16("depth");
    header.colorMode = cursor.u16("color mode");

    if (header.channels == 0U || header.channels > kMaxChannels) {
        throw ParseError(ErrorCode::InvalidHeader,
                         "invalid channel count " +
                             std::to_string(header.channels) +
                             " (PSD/PSB allows 1..56)",
                         12);
    }
    if (header.width == 0U || header.height == 0U ||
        header.width > kMaxDimension || header.height > kMaxDimension) {
        throw ParseError(ErrorCode::InvalidHeader,
                         "invalid canvas size " + std::to_string(header.width) +
                             "x" + std::to_string(header.height) +
                             " (PSD/PSB allows 1..300000)",
                         14);
    }
    if (header.depth != 1U && header.depth != 8U && header.depth != 16U &&
        header.depth != 32U) {
        throw ParseError(ErrorCode::UnsupportedFeature,
                         "unsupported bit depth " +
                             std::to_string(header.depth) +
                             " (this release reads 1, 8, 16, and 32-bit "
                             "channels)",
                         22);
    }
    validateModeDepth(header);
    if (header.channels < header.colorChannels()) {
        throw ParseError(ErrorCode::InvalidHeader,
                         "channel count " + std::to_string(header.channels) +
                             " is smaller than the " +
                             std::to_string(header.colorChannels()) +
                             " color channels required by the " +
                             std::string(colorModeName(header.mode())) +
                             " color mode",
                         12);
    }
    document.header = header;
    // The alpha/extra channels are a header property. Set the flag before the
    // optional layer-and-mask section is parsed so an absent (zero-length)
    // layer section cannot report a document with alpha as non-transparent.
    document.mergedTransparency = header.channels > header.colorChannels();
    if (header.mode() == ColorMode::Multichannel) {
        document.diagnostics.add(
            Severity::Info, DiagnosticCode::UnsupportedFeature,
            "multichannel document: all " +
                std::to_string(header.channels) +
                " planes are exposed as color/spot channels; the mode has no "
                "transparency channel",
            12);
    } else if (header.mode() != ColorMode::RGB &&
               header.mode() != ColorMode::Grayscale &&
               header.channels > header.colorChannels() + 1U) {
        // RGB and grayscale keep their pre-existing silent behaviour for
        // extra channels, so a corpus file that already read cleanly does not
        // gain an observation. For the modes added in 0.2.0 this is new
        // information worth reporting.
        document.diagnostics.add(
            Severity::Info, DiagnosticCode::InvalidValue,
            "header declares " + std::to_string(header.channels) +
                " channels for " + std::string(colorModeName(header.mode())) +
                " mode; plane " + std::to_string(header.colorChannels()) +
                " is the transparency channel (-1) and the remaining " +
                std::to_string(header.channels - header.colorChannels() - 1U) +
                " keep their plane index as the channel id",
            12);
    }
    if (header.depth == 32U) {
        document.diagnostics.add(
            Severity::Info, DiagnosticCode::UnsupportedBitDepth,
            "32-bit channels are exposed as native big-endian IEEE-754 binary32 "
            "bytes; conversion is the caller's decision",
            22);
    }
    if (header.depth == 1U) {
        document.diagnostics.add(
            Severity::Info, DiagnosticCode::UnsupportedBitDepth,
            "1-bit bitmap samples are exposed as one byte per sample holding "
            "the stored bit (Photoshop sets the bit for inked pixels); the "
            "bit is not rescaled or inverted",
            22);
    }

    const std::uint32_t colorModeLength =
        cursor.u32("color mode data length");
    if (colorModeLength > cursor.remaining()) {
        throw ParseError(ErrorCode::Truncated,
                         "color mode data is truncated", cursor.offset());
    }
    const std::uint64_t colorModeOffset = cursor.offset();
    const auto colorModeData =
        cursor.bytes(colorModeLength, "color mode data");
    document.colorModeData.assign(colorModeData.begin(), colorModeData.end());
    reportColorModeData(document, colorModeOffset);

    parseResources(cursor, document);

    const std::uint64_t budget =
        options.memoryBudget == 0U ? kDefaultMemoryBudget : options.memoryBudget;
    Budget memoryBudget(budget);
    parseLayerAndMask(cursor, document, options, memoryBudget);
    if (options.decodeComposite) {
        document.composite = parseComposite(cursor, document.header, options,
                                            memoryBudget, document.diagnostics,
                                            lazyContext);
        if (!cursor.empty()) {
            document.diagnostics.add(
                Severity::Warning, DiagnosticCode::TrailingBytes,
                "trailing bytes after the merged image data", cursor.offset());
        }
    } else {
        cursor.skip(cursor.remaining(), "undecoded merged image data");
    }
    return document;
}

} // namespace

namespace {

/// Parse with the public no-throw contract. `lazyContext` receives the merged
/// image span when the caller needs to decode composite planes later.
[[nodiscard]] Result<Document>
readDocumentChecked(std::span<const std::byte> bytes,
                    const ReadOptions& options, LazyContext* lazyContext) {
    try {
        return Result<Document>(readDocument(bytes, options, lazyContext));
    } catch (const ParseError& error) {
        return Result<Document>(
            Status::failure(error.code(), error.what(), error.offset()));
    } catch (const std::bad_alloc&) {
        return Result<Document>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "allocation failed while decoding channel data", 0));
    } catch (const std::exception& error) {
        return Result<Document>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    } catch (...) {
        return Result<Document>(
            Status::failure(ErrorCode::Malformed, "unknown parsing failure", 0));
    }
}

/// Read a whole file into memory. Shared by read(path) and Reader::open(path)
/// so their I/O errors are identical.
[[nodiscard]] Result<std::vector<std::byte>>
loadFileBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return Result<std::vector<std::byte>>(
            Status::failure(ErrorCode::IoError,
                            "cannot open " + path.string(), 0));
    }
    const std::streampos end = input.tellg();
    if (end < 0) {
        return Result<std::vector<std::byte>>(Status::failure(
            ErrorCode::IoError,
            "cannot determine the size of " + path.string(), 0));
    }
    const auto size = static_cast<std::uintmax_t>(end);
    if (size > std::numeric_limits<std::size_t>::max()) {
        return Result<std::vector<std::byte>>(Status::failure(
            ErrorCode::IoError, "file is too large address space", 0));
    }
    input.seekg(0, std::ios::beg);
    std::vector<std::byte> buffer;
    try {
        buffer.resize(static_cast<std::size_t>(size));
    } catch (const std::bad_alloc&) {
        return Result<std::vector<std::byte>>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "cannot allocate " + std::to_string(size) +
                " bytes to read " + path.string(),
            0));
    } catch (const std::exception& error) {
        return Result<std::vector<std::byte>>(Status::failure(
            ErrorCode::IoError,
            "cannot buffer " + std::to_string(size) + " bytes from " +
                path.string() + ": " + error.what(),
            0));
    }
    if (!buffer.empty()) {
        try {
            input.read(reinterpret_cast<char*>(buffer.data()),
                       static_cast<std::streamsize>(buffer.size()));
        } catch (const std::exception& error) {
            return Result<std::vector<std::byte>>(Status::failure(
                ErrorCode::IoError,
                "failed to read " + path.string() + ": " + error.what(), 0));
        }
        if (!input) {
            return Result<std::vector<std::byte>>(Status::failure(
                ErrorCode::IoError,
                "failed to read " + path.string(), 0));
        }
    }
    return Result<std::vector<std::byte>>(std::move(buffer));
}

/// Shared implementation of the public one-channel decode. `budget` is
/// supplied by the caller so Reader::decodeLayer can charge a layer against
/// one limit.
[[nodiscard]] Result<std::shared_ptr<const ChannelData>>
decodeChannelChecked(std::span<const std::byte> bytes, const Channel& channel,
                     std::uint64_t memoryBudget) {
    try {
        const std::uint64_t limit =
            memoryBudget == 0U ? kDefaultMemoryBudget : memoryBudget;
        Budget budget(limit);
        return decodeLayerChannelSpan(
            bytes, channel, isPsbImage(bytes), budget,
            "channel " + std::to_string(channel.id));
    } catch (const ParseError& error) {
        return Result<std::shared_ptr<const ChannelData>>(
            Status::failure(error.code(), error.what(), error.offset()));
    } catch (const std::bad_alloc&) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "allocation failed while decoding a channel", 0));
    } catch (const std::exception& error) {
        return Result<std::shared_ptr<const ChannelData>>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    } catch (...) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::Malformed, "unknown channel decode failure", 0));
    }
}

/// Decode one merged-image plane from a Reader's snapshot. Raw and RLE planes
/// use the plane's own span; ZIP planes share one stream and are sliced after
/// a full-composite inflate under the call's budget.
[[nodiscard]] Result<std::shared_ptr<const ChannelData>>
decodeCompositeChannelChecked(std::span<const std::byte> bytes,
                              const Document& document,
                              const LazyContext& context, std::int16_t id,
                              Budget& budget) {
    if (document.composite == nullptr) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::Malformed,
            "the document has no merged-image structure; read with "
            "decodeComposite = true (the file may also have no merged data)",
            0));
    }
    const ImageData& composite = *document.composite;
    std::size_t plane = 0;
    for (; plane < composite.channels.size(); ++plane) {
        if (composite.channels[plane].id == id) {
            break;
        }
    }
    if (plane == composite.channels.size()) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::Malformed,
            "the merged image has no channel with id " + std::to_string(id),
            0));
    }
    const Channel& channel = composite.channels[plane];
    if (channel.data != nullptr) {
        return channel.data;
    }
    if (!context.hasComposite) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::Malformed,
            "the reader has no recorded merged-image span for this document",
            0));
    }
    const Header& header = document.header;
    const std::string scope = "composite channel " + std::to_string(id);
    if (!detail::channelCompressionSupported(channel.depth,
                                             channel.compression)) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::UnsupportedFeature,
            "merged composite channel " + std::to_string(channel.id) +
                " uses " +
                compressionName(
                    static_cast<Compression>(channel.compression)) +
                " compression, which is not defined for " +
                std::to_string(header.depth) + "-bit samples",
            channel.dataOffset));
    }
#if !PSD_CORE_HAS_ZIP
    if (channel.compression == 2U || channel.compression == 3U) {
        const ParseError error =
            zipNotBuiltError(channel.compression, channel.dataOffset);
        return Result<std::shared_ptr<const ChannelData>>(
            Status::failure(error.code(), error.what(), error.offset()));
    }
#endif
    if (!spanInside(bytes, context.compositePayloadOffset,
                    context.compositePayloadLength)) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::Truncated,
            "the recorded merged-image span is outside the source bytes",
            context.compositePayloadOffset));
    }
    const std::uint64_t planeBytes = detail::decodedChannelBytes(
        header.width, header.height, header.depth, channel.dataOffset);

    if (channel.compression == 0U) {
        const std::uint64_t stored = detail::storedChannelBytes(
            header.width, header.height, header.depth, channel.dataOffset);
        if (!spanInside(bytes, channel.dataOffset, stored)) {
            return Result<std::shared_ptr<const ChannelData>>(Status::failure(
                ErrorCode::Truncated,
                "merged image data ends inside channel " +
                    std::to_string(channel.id),
                channel.dataOffset));
        }
        budget.charge(planeBytes, channel.dataOffset, scope);
        const auto payload = bytes.subspan(
            static_cast<std::size_t>(channel.dataOffset),
            static_cast<std::size_t>(stored));
        return makeChannelData(
            header.width, header.height, header.depth,
            detail::decodeRawChannel(payload, header.width, header.height,
                                     header.depth, channel.dataOffset,
                                     nullptr));
    }

    if (channel.compression == 1U) {
        const std::uint64_t countEntrySize = header.isPsb() ? 4U : 2U;
        const std::uint64_t countsBytes =
            static_cast<std::uint64_t>(header.height) * countEntrySize;
        const std::uint64_t countsOffset =
            context.compositePayloadOffset +
            static_cast<std::uint64_t>(plane) * countsBytes;
        if (!spanInside(bytes, countsOffset, countsBytes)) {
            return Result<std::shared_ptr<const ChannelData>>(Status::failure(
                ErrorCode::Truncated,
                "merged RLE row-count table for channel " +
                    std::to_string(channel.id) + " is outside the file",
                countsOffset));
        }
        // Only this plane's count slice is read, so the budget reflects what
        // the decode actually allocates (the eager path reads all planes).
        budget.charge(countsBytes, countsOffset, scope);
        Cursor countCursor(
            bytes.subspan(static_cast<std::size_t>(countsOffset),
                          static_cast<std::size_t>(countsBytes)),
            countsOffset);
        const auto counts = detail::readRleCounts(
            countCursor, header.height, header.isPsb(), countsOffset);
        if (channel.dataOffset == 0U ||
            channel.dataOffset > static_cast<std::uint64_t>(bytes.size())) {
            return Result<std::shared_ptr<const ChannelData>>(Status::failure(
                ErrorCode::Truncated,
                "merged RLE row data for channel " +
                    std::to_string(channel.id) + " starts outside the file",
                channel.dataOffset));
        }
        budget.charge(planeBytes, channel.dataOffset, scope);
        Cursor rowData(
            bytes.subspan(static_cast<std::size_t>(channel.dataOffset)),
            channel.dataOffset);
        std::vector<std::byte> samples = detail::decodeRleRows(
            rowData, counts, header.width, header.depth, channel.dataOffset,
            nullptr);
        if (header.depth == 1U) {
            samples = detail::unpackBits1(samples, header.width, header.height,
                                          channel.dataOffset);
        }
        return makeChannelData(header.width, header.height, header.depth,
                               std::move(samples));
    }

    // ZIP and ZIP with prediction: the merged section is one deflate stream
    // over all planes (or one stream per plane). Inflate it, then keep only
    // the requested plane; the budget is charged for the peak, not just the
    // returned plane.
#if PSD_CORE_HAS_ZIP
    const std::uint64_t compositeBytes =
        checkedMul(planeBytes, header.channels, channel.dataOffset,
                   "merged composite size");
    budget.charge(compositeBytes, context.compositePayloadOffset,
                  "merged composite");
    const std::span<const std::byte> payload = bytes.subspan(
        static_cast<std::size_t>(context.compositePayloadOffset),
        static_cast<std::size_t>(context.compositePayloadLength));
    std::size_t consumed = 0;
    std::vector<std::byte> all = detail::decodeZipComposite(
        payload, header.width, header.height, header.depth, header.channels,
        channel.compression == 3U, context.compositePayloadOffset, &consumed);
    if (all.size() != compositeBytes) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::Malformed,
            "merged composite ZIP decode produced " +
                std::to_string(all.size()) + " bytes, expected " +
                std::to_string(compositeBytes),
            context.compositePayloadOffset));
    }
    const auto begin =
        static_cast<std::ptrdiff_t>(plane * static_cast<std::size_t>(planeBytes));
    const auto end = static_cast<std::ptrdiff_t>(
        (plane + 1U) * static_cast<std::size_t>(planeBytes));
    std::vector<std::byte> planeBytesOut(all.begin() + begin,
                                         all.begin() + end);
    return makeChannelData(header.width, header.height, header.depth,
                           std::move(planeBytesOut));
#else
    const ParseError error =
        zipNotBuiltError(channel.compression, channel.dataOffset);
    return Result<std::shared_ptr<const ChannelData>>(
        Status::failure(error.code(), error.what(), error.offset()));
#endif
}

} // namespace

Result<Document> read(std::span<const std::byte> bytes,
                      const ReadOptions& options) {
    return readDocumentChecked(bytes, options, nullptr);
}

Result<Document> read(const std::filesystem::path& path,
                      const ReadOptions& options) {
    auto buffer = loadFileBytes(path);
    if (!buffer.ok()) {
        return Result<Document>(buffer.status());
    }
    return read(std::span<const std::byte>(buffer.value()), options);
}

Result<std::shared_ptr<const ChannelData>>
decodeChannel(std::span<const std::byte> bytes, const Channel& channel,
              std::uint64_t memoryBudget) {
    return decodeChannelChecked(bytes, channel, memoryBudget);
}

struct Reader::Impl {
    std::vector<std::byte> bytes;
    Document document;
    LazyContext context;
    std::uint64_t budget = kDefaultMemoryBudget;
};

Reader::Reader() : impl_(std::make_unique<Impl>()) {}

Reader::Reader(Reader&&) noexcept = default;
Reader& Reader::operator=(Reader&&) noexcept = default;
Reader::~Reader() = default;

Result<Reader> Reader::open(std::span<const std::byte> bytes,
                            const ReadOptions& options) {
    try {
        Reader reader;
        reader.impl_->bytes.assign(bytes.begin(), bytes.end());
        return finishOpen(reader, options);
    } catch (const std::bad_alloc&) {
        return Result<Reader>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "cannot copy the source bytes for a lazy reader", 0));
    } catch (const std::exception& error) {
        return Result<Reader>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    }
}

Result<Reader> Reader::open(const std::filesystem::path& path,
                            const ReadOptions& options) {
    auto buffer = loadFileBytes(path);
    if (!buffer.ok()) {
        return Result<Reader>(buffer.status());
    }
    try {
        Reader reader;
        reader.impl_->bytes = std::move(buffer).value();
        return finishOpen(reader, options);
    } catch (const std::bad_alloc&) {
        return Result<Reader>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "cannot buffer the source bytes for a lazy reader", 0));
    } catch (const std::exception& error) {
        return Result<Reader>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    }
}

Result<Reader> Reader::finishOpen(Reader& reader,
                                  const ReadOptions& options) {
    ReadOptions lazy = options;
    lazy.lazyChannels = true;
    auto document = readDocumentChecked(
        std::span<const std::byte>(reader.impl_->bytes), lazy,
        &reader.impl_->context);
    if (!document.ok()) {
        return Result<Reader>(document.status());
    }
    reader.impl_->document = std::move(document).value();
    reader.impl_->budget = options.memoryBudget == 0U
                               ? kDefaultMemoryBudget
                               : options.memoryBudget;
    return Result<Reader>(std::move(reader));
}

const Document& Reader::document() const noexcept {
    return impl_->document;
}

const Header& Reader::header() const noexcept {
    return impl_->document.header;
}

std::uint64_t Reader::memoryBudget() const noexcept {
    return impl_->budget;
}

Result<std::shared_ptr<const ChannelData>>
Reader::decodeChannel(const Channel& channel,
                      std::uint64_t memoryBudget) const {
    try {
        const std::uint64_t limit =
            memoryBudget == 0U ? impl_->budget : memoryBudget;
        Budget budget(limit);
        return decodeLayerChannelSpan(
            std::span<const std::byte>(impl_->bytes), channel,
            impl_->document.header.isPsb(), budget,
            "channel " + std::to_string(channel.id));
    } catch (const ParseError& error) {
        return Result<std::shared_ptr<const ChannelData>>(
            Status::failure(error.code(), error.what(), error.offset()));
    } catch (const std::bad_alloc&) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "allocation failed while decoding a channel", 0));
    } catch (const std::exception& error) {
        return Result<std::shared_ptr<const ChannelData>>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    }
}

Result<std::vector<std::shared_ptr<const ChannelData>>>
Reader::decodeLayer(const Layer& layer, std::uint64_t memoryBudget) const {
    try {
        const std::uint64_t limit =
            memoryBudget == 0U ? impl_->budget : memoryBudget;
        Budget budget(limit);
        std::vector<std::shared_ptr<const ChannelData>> result;
        result.reserve(layer.channels.size());
        for (const auto& channel : layer.channels) {
            const auto decoded = decodeLayerChannelSpan(
                std::span<const std::byte>(impl_->bytes), channel,
                impl_->document.header.isPsb(), budget,
                "channel " + std::to_string(channel.id));
            if (!decoded.ok()) {
                return Result<std::vector<std::shared_ptr<const ChannelData>>>(
                    decoded.status());
            }
            result.push_back(decoded.value());
        }
        return Result<std::vector<std::shared_ptr<const ChannelData>>>(
            std::move(result));
    } catch (const ParseError& error) {
        return Result<std::vector<std::shared_ptr<const ChannelData>>>(
            Status::failure(error.code(), error.what(), error.offset()));
    } catch (const std::bad_alloc&) {
        return Result<std::vector<std::shared_ptr<const ChannelData>>>(
            Status::failure(ErrorCode::MemoryBudgetExceeded,
                            "allocation failed while decoding a layer", 0));
    } catch (const std::exception& error) {
        return Result<std::vector<std::shared_ptr<const ChannelData>>>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    }
}

Result<std::shared_ptr<const ChannelData>>
Reader::decodeCompositeChannel(std::int16_t id,
                               std::uint64_t memoryBudget) const {
    try {
        const std::uint64_t limit =
            memoryBudget == 0U ? impl_->budget : memoryBudget;
        Budget budget(limit);
        return decodeCompositeChannelChecked(
            std::span<const std::byte>(impl_->bytes), impl_->document,
            impl_->context, id, budget);
    } catch (const ParseError& error) {
        return Result<std::shared_ptr<const ChannelData>>(
            Status::failure(error.code(), error.what(), error.offset()));
    } catch (const std::bad_alloc&) {
        return Result<std::shared_ptr<const ChannelData>>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "allocation failed while decoding the merged composite", 0));
    } catch (const std::exception& error) {
        return Result<std::shared_ptr<const ChannelData>>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    }
}

} // namespace psd
