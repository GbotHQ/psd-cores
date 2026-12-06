// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/diagnostics.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace psd {

/// Safety limit on nested group depth. A PSD/PSB layer list is a flat array, so
/// a hostile file can describe arbitrarily deep nesting. The reader flattens
/// groups nested deeper than this at the enclosing level and reports
/// DiagnosticCode::LayerStructureRepaired; the writer rejects a model deeper
/// than this with ErrorCode::UnsupportedFeature. The limit keeps reader and
/// writer recursion (and Layer destruction) well inside a normal thread stack.
inline constexpr std::uint32_t kMaxLayerDepth = 128U;

/// Rectangle in PSD canvas coordinates. PSD stores top/left/bottom/right;
/// right and bottom are exclusive.
struct Rect {
    std::int32_t top = 0;
    std::int32_t left = 0;
    std::int32_t bottom = 0;
    std::int32_t right = 0;

    /// Saturating difference. Valid PSD rectangles fit in int32, but a
    /// malformed record can carry INT32_MIN/INT32_MAX corners; computing the
    /// difference in int32 would be signed overflow (UB) before the reader can
    /// reject the value.
    [[nodiscard]] constexpr std::int32_t width() const noexcept {
        const std::int64_t delta =
            static_cast<std::int64_t>(right) - static_cast<std::int64_t>(left);
        if (delta > std::numeric_limits<std::int32_t>::max()) {
            return std::numeric_limits<std::int32_t>::max();
        }
        if (delta < std::numeric_limits<std::int32_t>::min()) {
            return std::numeric_limits<std::int32_t>::min();
        }
        return static_cast<std::int32_t>(delta);
    }
    [[nodiscard]] constexpr std::int32_t height() const noexcept {
        const std::int64_t delta = static_cast<std::int64_t>(bottom) -
                                   static_cast<std::int64_t>(top);
        if (delta > std::numeric_limits<std::int32_t>::max()) {
            return std::numeric_limits<std::int32_t>::max();
        }
        if (delta < std::numeric_limits<std::int32_t>::min()) {
            return std::numeric_limits<std::int32_t>::min();
        }
        return static_cast<std::int32_t>(delta);
    }
    [[nodiscard]] constexpr bool empty() const noexcept {
        return right <= left || bottom <= top;
    }

    friend constexpr bool operator==(const Rect&, const Rect&) = default;
};

enum class ColorMode : std::uint16_t {
    Bitmap = 0,
    Grayscale = 1,
    Indexed = 2,
    RGB = 3,
    CMYK = 4,
    Multichannel = 7,
    Duotone = 8,
    Lab = 9,
};

[[nodiscard]] const char* colorModeName(ColorMode mode) noexcept;

/// Whether `value` is one of the color modes the PSD specification defines
/// (0, 1, 2, 3, 4, 7, 8, 9).
[[nodiscard]] bool isKnownColorMode(std::uint16_t value) noexcept;

/// Whether the mode's stored sample layout is defined at `depth`. Bitmap is
/// 1-bit only, Indexed is 8-bit only, and every other documented mode reads
/// and writes 8, 16, or 32-bit samples.
[[nodiscard]] bool colorModeAllowsDepth(ColorMode mode,
                                        std::uint16_t depth) noexcept;

enum class Compression : std::uint16_t {
    Raw = 0,
    RLE = 1,
    Zip = 2,
    ZipPrediction = 3,
};

[[nodiscard]] const char* compressionName(Compression compression) noexcept;

struct Header {
    std::uint16_t version = 1;  ///< 1 = PSD, 2 = PSB
    std::uint16_t channels = 0; ///< merged image channel count (includes alpha)
    std::uint32_t height = 0;
    std::uint32_t width = 0;
    std::uint16_t depth = 8;      ///< 1, 8, 16, or 32
    std::uint16_t colorMode = 3;  ///< see ColorMode

    [[nodiscard]] constexpr bool isPsb() const noexcept { return version == 2; }
    [[nodiscard]] constexpr ColorMode mode() const noexcept {
        return static_cast<ColorMode>(colorMode);
    }
    /// Number of color channels the mode stores before the optional alpha and
    /// further extra channels: 3 for RGB and Lab, 4 for CMYK, 1 for Bitmap,
    /// Grayscale, Indexed and Duotone, and every declared channel for
    /// Multichannel (which has no transparency channel of its own).
    [[nodiscard]] std::uint16_t colorChannels() const noexcept;
};

/// Merged-image channel ids in stored plane order.
///
/// The first `colorChannels()` planes keep their index. In every mode except
/// Multichannel the next plane is the transparency channel and gets id -1;
/// further planes keep their index (4, 5, ...). A Multichannel document has no
/// transparency plane, so every plane keeps its index.
[[nodiscard]] std::vector<std::int16_t>
compositeChannelIds(const Header& header);

struct AdditionalInfo {
    std::array<char, 4> signature{{'8', 'B', 'I', 'M'}};
    std::array<char, 4> key{{'\0', '\0', '\0', '\0'}};
    std::vector<std::byte> data;
    /// Absolute file offset of the block signature.
    std::uint64_t offset = 0;
    /// Absolute file offset of the block's data bytes.
    std::uint64_t dataOffset = 0;
};

struct ResourceBlock {
    std::array<char, 4> signature{{'8', 'B', 'I', 'M'}};
    std::uint16_t id = 0;
    std::string name; ///< UTF-8 (decoded from MacRoman Pascal string)
    std::vector<std::byte> data;
};

/// Resource 1005 fields. Resolution values are in pixels per unit.
struct Resolution {
    double horizontal = 72.0;
    double vertical = 72.0;
    std::uint16_t horizontalUnit = 1; ///< 1 = pixels per inch, 2 = per cm
    std::uint16_t verticalUnit = 1;
    std::uint16_t widthUnit = 1;
    std::uint16_t heightUnit = 1;
};

struct Mask {
    Rect rect;
    std::uint8_t defaultColor = 0;
    std::uint8_t flags = 0;
    bool hasReal = false;
    std::uint8_t realFlags = 0;
    std::uint8_t realUserBackground = 0;
    Rect realRect;
    /// Bytes after the known fields (vector-mask parameters, padding, unknown
    /// data), preserved verbatim.
    std::vector<std::byte> extra;

    [[nodiscard]] bool positionRelativeToLayer() const noexcept {
        return (flags & 0x01U) != 0;
    }
    [[nodiscard]] bool disabled() const noexcept {
        return (flags & 0x02U) != 0;
    }
    [[nodiscard]] bool inverted() const noexcept {
        return (flags & 0x04U) != 0;
    }
    [[nodiscard]] bool fromRender() const noexcept {
        return (flags & 0x08U) != 0;
    }
    [[nodiscard]] bool parametersApplied() const noexcept {
        return (flags & 0x10U) != 0;
    }

    // The real-mask flag byte has the same layout as `flags` but describes the
    // combined vector/pixel mask. These accessors read `realFlags`; using the
    // user-mask accessors on it would report the wrong bits.
    [[nodiscard]] bool realPositionRelativeToLayer() const noexcept {
        return (realFlags & 0x01U) != 0;
    }
    [[nodiscard]] bool realDisabled() const noexcept {
        return (realFlags & 0x02U) != 0;
    }
    [[nodiscard]] bool realInverted() const noexcept {
        return (realFlags & 0x04U) != 0;
    }
    [[nodiscard]] bool realFromRender() const noexcept {
        return (realFlags & 0x08U) != 0;
    }
    [[nodiscard]] bool realParametersApplied() const noexcept {
        return (realFlags & 0x10U) != 0;
    }
};

/// Decoded planar channel. Samples are stored in their native PSD form:
/// big-endian unsigned 8/16-bit integers, or big-endian IEEE-754 binary32 for
/// 32-bit documents. No color conversion, normalization, or premultiplication
/// is performed.
struct ChannelData {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    /// Native document depth: 1, 8, 16, or 32.
    ///
    /// A 1-bit (Bitmap mode) channel is expanded at read time to one byte per
    /// sample holding the stored bit, 0 or 1; the samples are not rescaled to
    /// 8 bits and the bit is not inverted (Photoshop sets the bit for inked
    /// pixels).
    std::uint16_t depth = 8;
    std::vector<std::byte> bytes;

    /// Bytes per stored sample: 1 for depth 1 and 8, 2 for 16, 4 for 32.
    [[nodiscard]] std::size_t bytesPerSample() const noexcept {
        return depth == 32 ? 4U : (depth == 16 ? 2U : 1U);
    }
    [[nodiscard]] std::size_t rowBytes() const noexcept {
        return static_cast<std::size_t>(width) * bytesPerSample();
    }
    [[nodiscard]] std::span<const std::byte> row(std::uint32_t y) const noexcept;
    /// 8-bit sample, or the stored 0/1 bit of a 1-bit channel.
    [[nodiscard]] std::uint8_t sample8(std::uint32_t x,
                                       std::uint32_t y) const noexcept;
    [[nodiscard]] std::uint16_t sample16(std::uint32_t x,
                                         std::uint32_t y) const noexcept;
    [[nodiscard]] float sampleFloat(std::uint32_t x,
                                    std::uint32_t y) const noexcept;
};

struct Channel {
    std::int16_t id = 0; ///< 0/1/2 color, -1 alpha, -2 user mask, -3 real mask
    std::uint16_t compression = 0;
    std::uint16_t depth = 8;
    std::uint64_t dataLength = 0; ///< stored length, including compression field
    /// Null when the channel was not decoded (caller opted out, or a
    /// diagnostic explains why).
    std::shared_ptr<const ChannelData> data;
    /// Absolute file offset of this channel's stored payload. For a layer,
    /// mask, or group-section channel it is the byte after the channel's
    /// 2-byte compression field. For a merged-image channel it is the start of
    /// the plane's row data (raw and RLE) or of the merged ZIP stream. 0 when
    /// the channel did not come from a parsed file, for example a model built
    /// for the writer; such a channel cannot be decoded lazily.
    ///
    /// The span is meaningful for a channel produced by read() even when
    /// `data` is null, which is what makes an on-demand decode possible.
    std::uint64_t dataOffset = 0;
    /// Plane dimensions the reader computed for this channel: the layer
    /// rectangle for pixel channels, the mask rectangle for -2/-3 channels,
    /// the group-section rectangle for a group's opening record, and the
    /// canvas for merged-image channels. 0x0 for a channel whose record has no
    /// area. Equal to `data->width`/`data->height` once the channel is decoded.
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    [[nodiscard]] bool decoded() const noexcept { return data != nullptr; }
};

struct ImageData {
    std::uint16_t compression = 0;
    std::vector<Channel> channels;

    [[nodiscard]] const Channel* find(std::int16_t id) const noexcept;
};

enum class LayerKind : std::uint8_t {
    Pixel,
    Group,
    Text,
    Adjustment,
    Fill,
    SmartObject,
    Unknown,
};

[[nodiscard]] const char* layerKindName(LayerKind kind) noexcept;

enum class SectionDivider : std::uint8_t {
    None = 0,
    OpenFolder = 1,
    ClosedFolder = 2,
    Bounding = 3,
};

[[nodiscard]] const char* sectionDividerName(SectionDivider divider) noexcept;

/// A group's bounding section-divider record (lsct/lsdk type 3). PSD/PSB
/// serializes a group as: bounding record, child records, closing group
/// record. Layer's normal fields describe the closing record; this struct
/// preserves the bounding record and its additional-info blocks.
struct GroupSection {
    Rect rect;
    std::string name;
    std::string unicodeName;
    std::vector<Channel> channels;
    std::optional<Mask> mask;
    std::array<char, 4> blendMode{{'n', 'o', 'r', 'm'}};
    std::uint8_t opacity = 255;
    std::uint8_t fillOpacity = 255;
    std::uint8_t clipping = 0;
    std::uint8_t flags = 0;
    std::vector<std::byte> blendingRanges;
    std::vector<AdditionalInfo> additionalInfo;
    std::int32_t serializedIndex = -1;
};

struct Layer {
    std::int32_t psdId = -1;    ///< lyid; -1 when absent
    std::string name;           ///< UTF-8 from the record's Pascal name
    std::string unicodeName;    ///< UTF-8 from luni when present
    Rect rect;
    LayerKind kind = LayerKind::Unknown;
    std::vector<Channel> channels;
    std::optional<Mask> mask;
    std::array<char, 4> blendMode{{'n', 'o', 'r', 'm'}};
    std::uint8_t opacity = 255;
    std::uint8_t fillOpacity = 255;
    std::uint8_t clipping = 0;
    std::uint8_t flags = 0;
    std::vector<std::byte> blendingRanges;
    /// Every additional-info block, including the ones interpreted into fields
    /// above, preserved byte-for-byte for round-trip.
    std::vector<AdditionalInfo> additionalInfo;
    /// Group children in document order; empty for leaves.
    std::vector<Layer> children;
    /// Index of this layer's primary record in the flat serialized list. For
    /// a group this is the closing record; `groupSection` carries the opening
    /// bounding record.
    std::int32_t serializedIndex = -1;
    SectionDivider divider = SectionDivider::None;
    /// Present for groups only: the opening bounding record.
    std::optional<GroupSection> groupSection;

    [[nodiscard]] bool visible() const noexcept { return (flags & 0x02U) == 0; }
    [[nodiscard]] bool transparencyProtected() const noexcept {
        return (flags & 0x01U) != 0;
    }
    [[nodiscard]] bool isGroup() const noexcept {
        return kind == LayerKind::Group;
    }
    [[nodiscard]] const std::string& displayName() const noexcept {
        return unicodeName.empty() ? name : unicodeName;
    }
};

/// Color table of an Indexed document, from the color mode data section.
///
/// Photoshop stores the table as three 256-byte planes (red, green, blue), not
/// as 256 interleaved RGB triples; `entries[i]` is the interleaved color of
/// palette index `i`.
struct IndexedColorTable {
    std::array<std::array<std::uint8_t, 3>, 256> entries{};
};

struct Document {
    Header header;
    /// Raw color mode data section, preserved byte-for-byte. For Indexed this
    /// is the 768-byte color table; for Duotone it holds the ink/tone data,
    /// whose layout the PSD specification leaves undocumented. It is never
    /// reinterpreted into pixels and never discarded.
    std::vector<std::byte> colorModeData;
    std::vector<ResourceBlock> imageResources;
    std::vector<Layer> layers;
    std::shared_ptr<const ImageData> composite;
    std::vector<std::byte> globalLayerMaskInfo;
    std::vector<AdditionalInfo> globalAdditionalInfo;
    std::optional<Resolution> resolution;
    bool mergedTransparency = false;
    Diagnostics diagnostics;

    [[nodiscard]] const ResourceBlock* findResource(std::uint16_t id) const
        noexcept;
    [[nodiscard]] const ResourceBlock* iccProfile() const noexcept {
        return findResource(1039);
    }
    /// Parse the color mode data as an Indexed color table. Returns nullopt
    /// unless the document is Indexed and the section holds at least 768
    /// bytes. The reader reports a short table through Diagnostics.
    [[nodiscard]] std::optional<IndexedColorTable>
    indexedColorTable() const noexcept;
    [[nodiscard]] const Channel* findCompositeChannel(std::int16_t id) const
        noexcept;
};

/// Convert a four-character code (blend mode, key) to an ASCII string.
[[nodiscard]] std::string fourccToString(const std::array<char, 4>& code);

} // namespace psd
