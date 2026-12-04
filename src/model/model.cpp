// SPDX-License-Identifier: BSD-2-Clause
#include "psd/model.h"

#include "psd/result.h"
#include "psd/version.h"

#include <bit>
#include <cstdint>
#include <string>
#include <string_view>

namespace psd {
namespace {

[[nodiscard]] std::uint16_t loadBe16(const std::byte* data) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[0]))
         << 8U) |
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[1])));
}

[[nodiscard]] std::uint32_t loadBe32(const std::byte* data) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[0]))
            << 24U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[1]))
            << 16U) |
           (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[2]))
            << 8U) |
           static_cast<std::uint32_t>(
               std::to_integer<std::uint8_t>(data[3]));
}

[[nodiscard]] std::string truncateUtf8(std::string_view text,
                                       std::size_t limit) {
    if (text.size() <= limit) {
        return std::string(text);
    }
    std::size_t end = limit;
    while (end > 0U &&
           (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
        --end;
    }
    std::string result(text.substr(0U, end));
    result += "...";
    return result;
}

} // namespace

const char* errorCodeName(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::None:
        return "none";
    case ErrorCode::IoError:
        return "io-error";
    case ErrorCode::InvalidSignature:
        return "invalid-signature";
    case ErrorCode::UnsupportedVersion:
        return "unsupported-version";
    case ErrorCode::Truncated:
        return "truncated";
    case ErrorCode::Malformed:
        return "malformed";
    case ErrorCode::InvalidHeader:
        return "invalid-header";
    case ErrorCode::UnsupportedFeature:
        return "unsupported-feature";
    case ErrorCode::MemoryBudgetExceeded:
        return "memory-budget-exceeded";
    case ErrorCode::NotImplemented:
        return "not-implemented";
    }
    return "unknown";
}

Status Status::failure(ErrorCode code, std::string message,
                       std::uint64_t offset) {
    Status status;
    status.code = code;
    status.message = std::move(message);
    status.offset = offset;
    return status;
}

const char* severityName(Severity severity) noexcept {
    switch (severity) {
    case Severity::Info:
        return "info";
    case Severity::Warning:
        return "warning";
    case Severity::Error:
        return "error";
    }
    return "unknown";
}

const char* diagnosticCodeName(DiagnosticCode code) noexcept {
    switch (code) {
    case DiagnosticCode::None:
        return "none";
    case DiagnosticCode::UnsupportedCompression:
        return "unsupported-compression";
    case DiagnosticCode::UnsupportedBitDepth:
        return "unsupported-bit-depth";
    case DiagnosticCode::UnsupportedColorMode:
        return "unsupported-color-mode";
    case DiagnosticCode::UnsupportedFeature:
        return "unsupported-feature";
    case DiagnosticCode::UnsupportedMaskParameters:
        return "unsupported-mask-parameters";
    case DiagnosticCode::MalformedBlock:
        return "malformed-block";
    case DiagnosticCode::TruncatedBlock:
        return "truncated-block";
    case DiagnosticCode::InvalidValue:
        return "invalid-value";
    case DiagnosticCode::LayerStructureRepaired:
        return "layer-structure-repaired";
    case DiagnosticCode::UnknownSectionDivider:
        return "unknown-section-divider";
    case DiagnosticCode::MissingComposite:
        return "missing-composite";
    case DiagnosticCode::MemoryBudget:
        return "memory-budget";
    case DiagnosticCode::TrailingBytes:
        return "trailing-bytes";
    case DiagnosticCode::DuplicateLayerInfo:
        return "duplicate-layer-info";
    case DiagnosticCode::PreservationDropped:
        return "preservation-dropped";
    case DiagnosticCode::UnrepresentableText:
        return "unrepresentable-text";
    }
    return "unknown";
}

void Diagnostics::add(Severity severity, DiagnosticCode code,
                      std::string message, std::uint64_t offset,
                      std::string_view layerPath) {
    if (items_.size() >= kMaxItems) {
        ++suppressed_;
        return;
    }
    Diagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.code = code;
    diagnostic.message = truncateUtf8(message, kMaxMessageBytes);
    diagnostic.offset = offset;
    diagnostic.layerPath = truncateUtf8(layerPath, kMaxLayerPathBytes);
    items_.push_back(std::move(diagnostic));
}

bool Diagnostics::hasErrors() const noexcept {
    for (const auto& item : items_) {
        if (item.severity == Severity::Error) {
            return true;
        }
    }
    return false;
}

std::size_t Diagnostics::count(Severity severity) const noexcept {
    std::size_t total = 0;
    for (const auto& item : items_) {
        if (item.severity == severity) {
            ++total;
        }
    }
    return total;
}

std::size_t Diagnostics::count(DiagnosticCode code) const noexcept {
    std::size_t total = 0;
    for (const auto& item : items_) {
        if (item.code == code) {
            ++total;
        }
    }
    return total;
}

const char* colorModeName(ColorMode mode) noexcept {
    switch (mode) {
    case ColorMode::Bitmap:
        return "bitmap";
    case ColorMode::Grayscale:
        return "grayscale";
    case ColorMode::Indexed:
        return "indexed";
    case ColorMode::RGB:
        return "rgb";
    case ColorMode::CMYK:
        return "cmyk";
    case ColorMode::Multichannel:
        return "multichannel";
    case ColorMode::Duotone:
        return "duotone";
    case ColorMode::Lab:
        return "lab";
    }
    return "unknown";
}

bool isKnownColorMode(std::uint16_t value) noexcept {
    switch (static_cast<ColorMode>(value)) {
    case ColorMode::Bitmap:
    case ColorMode::Grayscale:
    case ColorMode::Indexed:
    case ColorMode::RGB:
    case ColorMode::CMYK:
    case ColorMode::Multichannel:
    case ColorMode::Duotone:
    case ColorMode::Lab:
        return true;
    }
    return false;
}

bool colorModeAllowsDepth(ColorMode mode, std::uint16_t depth) noexcept {
    switch (mode) {
    case ColorMode::Bitmap:
        return depth == 1U;
    case ColorMode::Indexed:
        return depth == 8U;
    case ColorMode::Grayscale:
    case ColorMode::RGB:
    case ColorMode::CMYK:
    case ColorMode::Multichannel:
    case ColorMode::Duotone:
    case ColorMode::Lab:
        return depth == 8U || depth == 16U || depth == 32U;
    }
    return false;
}

const char* compressionName(Compression compression) noexcept {
    switch (compression) {
    case Compression::Raw:
        return "raw";
    case Compression::RLE:
        return "rle";
    case Compression::Zip:
        return "zip";
    case Compression::ZipPrediction:
        return "zip-prediction";
    }
    return "unknown";
}

const char* layerKindName(LayerKind kind) noexcept {
    switch (kind) {
    case LayerKind::Pixel:
        return "pixel";
    case LayerKind::Group:
        return "group";
    case LayerKind::Text:
        return "text";
    case LayerKind::Adjustment:
        return "adjustment";
    case LayerKind::Fill:
        return "fill";
    case LayerKind::SmartObject:
        return "smart-object";
    case LayerKind::Unknown:
        return "unknown";
    }
    return "unknown";
}

const char* sectionDividerName(SectionDivider divider) noexcept {
    switch (divider) {
    case SectionDivider::None:
        return "none";
    case SectionDivider::OpenFolder:
        return "open-folder";
    case SectionDivider::ClosedFolder:
        return "closed-folder";
    case SectionDivider::Bounding:
        return "bounding";
    }
    return "unknown";
}

std::uint16_t Header::colorChannels() const noexcept {
    switch (mode()) {
    case ColorMode::RGB:
    case ColorMode::Lab:
        return 3;
    case ColorMode::CMYK:
        return 4;
    case ColorMode::Multichannel:
        // Every plane of a multichannel document is a color/spot plane; the
        // mode has no transparency channel.
        return channels;
    default:
        return 1;
    }
}

std::vector<std::int16_t> compositeChannelIds(const Header& header) {
    const std::uint16_t base = header.colorChannels();
    std::vector<std::int16_t> ids;
    ids.reserve(header.channels);
    for (std::uint16_t index = 0; index < header.channels; ++index) {
        if (index < base || header.mode() == ColorMode::Multichannel) {
            ids.push_back(static_cast<std::int16_t>(index));
        } else if (index == base) {
            ids.push_back(-1);
        } else {
            ids.push_back(static_cast<std::int16_t>(index));
        }
    }
    return ids;
}

std::string fourccToString(const std::array<char, 4>& code) {
    std::string result;
    result.reserve(4);
    for (char value : code) {
        result.push_back(value);
    }
    return result;
}

std::span<const std::byte> ChannelData::row(std::uint32_t y) const noexcept {
    if (y >= height) {
        return {};
    }
    const std::size_t stride = rowBytes();
    const std::size_t offset = static_cast<std::size_t>(y) * stride;
    if (offset > bytes.size() || stride > bytes.size() - offset) {
        return {};
    }
    return std::span<const std::byte>(bytes.data() + offset, stride);
}

std::uint8_t ChannelData::sample8(std::uint32_t x,
                                  std::uint32_t y) const noexcept {
    if (depth != 8U && depth != 1U) {
        return 0;
    }
    const auto rowBytesView = row(y);
    if (x >= width || rowBytesView.empty()) {
        return 0;
    }
    return std::to_integer<std::uint8_t>(rowBytesView[x]);
}

std::uint16_t ChannelData::sample16(std::uint32_t x,
                                    std::uint32_t y) const noexcept {
    if (depth != 16U) {
        return 0;
    }
    const auto rowBytesView = row(y);
    const std::size_t index = static_cast<std::size_t>(x) * 2U;
    if (x >= width || rowBytesView.empty() || index + 1U >= rowBytesView.size()) {
        return 0;
    }
    return loadBe16(rowBytesView.data() + index);
}

float ChannelData::sampleFloat(std::uint32_t x, std::uint32_t y) const noexcept {
    if (depth != 32U) {
        return 0.0F;
    }
    const auto rowBytesView = row(y);
    const std::size_t index = static_cast<std::size_t>(x) * 4U;
    if (x >= width || rowBytesView.empty() ||
        index + 3U >= rowBytesView.size()) {
        return 0.0F;
    }
    const std::uint32_t bits = loadBe32(rowBytesView.data() + index);
    return std::bit_cast<float>(bits);
}

const Channel* ImageData::find(std::int16_t id) const noexcept {
    for (const auto& channel : channels) {
        if (channel.id == id) {
            return &channel;
        }
    }
    return nullptr;
}

const ResourceBlock*
Document::findResource(std::uint16_t id) const noexcept {
    for (const auto& resource : imageResources) {
        if (resource.id == id) {
            return &resource;
        }
    }
    return nullptr;
}

std::optional<IndexedColorTable>
Document::indexedColorTable() const noexcept {
    if (header.mode() != ColorMode::Indexed || colorModeData.size() < 768U) {
        return std::nullopt;
    }
    IndexedColorTable table;
    for (std::size_t index = 0; index < 256U; ++index) {
        table.entries[index][0] =
            std::to_integer<std::uint8_t>(colorModeData[index]);
        table.entries[index][1] =
            std::to_integer<std::uint8_t>(colorModeData[256U + index]);
        table.entries[index][2] =
            std::to_integer<std::uint8_t>(colorModeData[512U + index]);
    }
    return table;
}

const Channel* Document::findCompositeChannel(std::int16_t id) const noexcept {
    return composite != nullptr ? composite->find(id) : nullptr;
}

const char* versionString() noexcept {
    return PSD_CORE_VERSION_STRING;
}

} // namespace psd
