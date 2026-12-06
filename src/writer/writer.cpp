// SPDX-License-Identifier: BSD-2-Clause
#include "psd/writer.h"

#include "codecs/channel_codec.h"
#if PSD_CORE_HAS_ZIP
#include "codecs/zip_codec.h"
#endif
#include "model/text.h"
#include "reader/byte_reader.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <limits>
#include <new>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace psd {
namespace {

using detail::ParseError;

constexpr std::array<char, 4> k8bim{{'8', 'B', 'I', 'M'}};
constexpr std::uint16_t kMaxChannels = 56U;
constexpr std::uint32_t kMaxDimensionPsd = 30000U;
constexpr std::uint32_t kMaxDimensionPsb = 300000U;
constexpr std::int32_t kMaxLayerRecords = 32767;

[[noreturn]] void fail(ErrorCode code, std::string message) {
    throw ParseError(code, std::move(message), 0);
}

[[nodiscard]] bool fourccEquals(const std::array<char, 4>& code,
                                std::string_view text) noexcept {
    if (text.size() != 4U) {
        return false;
    }
    for (std::size_t index = 0; index < 4U; ++index) {
        if (code[index] != text[index]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::string fourccOf(const std::array<char, 4>& code) {
    return fourccToString(code);
}

[[nodiscard]] bool isTagSignature(const std::array<char, 4>& code) noexcept {
    return fourccEquals(code, "8BIM") || fourccEquals(code, "8B64");
}

[[nodiscard]] bool
isResourceSignature(const std::array<char, 4>& code) noexcept {
    return fourccEquals(code, "8BIM") || fourccEquals(code, "MeSa") ||
           fourccEquals(code, "AgHg") || fourccEquals(code, "PHUT") ||
           fourccEquals(code, "DCSR");
}

[[nodiscard]] bool isBigKey(const std::array<char, 4>& key) noexcept {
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

/// Keys whose semantics the model represents directly. They are regenerated
/// from model fields instead of being copied from additionalInfo.
[[nodiscard]] bool isInterpretedLayerKey(const std::array<char, 4>& key)
    noexcept {
    return fourccEquals(key, "lyid") || fourccEquals(key, "luni") ||
           fourccEquals(key, "lsct") || fourccEquals(key, "lsdk") ||
           fourccEquals(key, "iOpa");
}

[[nodiscard]] bool isRegeneratedGlobalKey(const std::array<char, 4>& key)
    noexcept {
    return fourccEquals(key, "Lr16") || fourccEquals(key, "Lr32");
}

class ByteWriter {
public:
    void u8(std::uint8_t value) {
        bytes_.push_back(static_cast<std::byte>(value));
    }
    void u16(std::uint16_t value) {
        u8(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
        u8(static_cast<std::uint8_t>(value & 0xFFU));
    }
    void i16(std::int16_t value) {
        u16(static_cast<std::uint16_t>(value));
    }
    void u32(std::uint32_t value) {
        u8(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
        u8(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
        u8(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
        u8(static_cast<std::uint8_t>(value & 0xFFU));
    }
    void i32(std::int32_t value) {
        u32(static_cast<std::uint32_t>(value));
    }
    void u64(std::uint64_t value) {
        for (int shift = 56; shift >= 0; shift -= 8) {
            u8(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
        }
    }
    void fourcc(const std::array<char, 4>& code) {
        for (const char value : code) {
            u8(static_cast<std::uint8_t>(value));
        }
    }
    void raw(std::span<const std::byte> data) {
        bytes_.insert(bytes_.end(), data.begin(), data.end());
    }
    void raw(const std::vector<std::byte>& data) {
        raw(std::span<const std::byte>(data));
    }
    void zeros(std::size_t count) {
        bytes_.insert(bytes_.end(), count, std::byte{0});
    }
    void append(const ByteWriter& other) { raw(other.bytes_); }
    [[nodiscard]] std::size_t size() const noexcept { return bytes_.size(); }
    [[nodiscard]] const std::vector<std::byte>& bytes() const noexcept {
        return bytes_;
    }
    [[nodiscard]] std::vector<std::byte> take() { return std::move(bytes_); }

private:
    std::vector<std::byte> bytes_;
};

void requireU32(std::size_t size, std::string_view what) {
    if (static_cast<std::uint64_t>(size) > UINT32_MAX) {
        fail(ErrorCode::UnsupportedFeature,
             std::string(what) + " exceeds the PSD 32-bit length limit");
    }
}

void writeLength32(ByteWriter& out, std::size_t size, std::string_view what) {
    requireU32(size, what);
    out.u32(static_cast<std::uint32_t>(size));
}

void writeLength(ByteWriter& out, std::size_t size, bool isPsb,
                 std::string_view what) {
    if (isPsb) {
        out.u64(static_cast<std::uint64_t>(size));
    } else {
        writeLength32(out, size, what);
    }
}

/// Bound the stored error path. Layer names come from untrusted files and a
/// deep tree multiplies them; diagnostics already cap the text they retain.
[[nodiscard]] std::string truncatePath(std::string path) {
    constexpr std::size_t kMaxPathBytes = 512U;
    if (path.size() <= kMaxPathBytes) {
        return path;
    }
    std::size_t end = kMaxPathBytes;
    while (end > 0U &&
           (static_cast<unsigned char>(path[end]) & 0xC0U) == 0x80U) {
        --end;
    }
    path.resize(end);
    path += "...";
    return path;
}

[[nodiscard]] std::string keyText(const std::array<char, 4>& key) {
    std::string text = fourccOf(key);
    std::string escaped;
    escaped.reserve(text.size());
    for (const char value : text) {
        const auto code = static_cast<unsigned char>(value);
        if (code >= 0x20U && code < 0x7FU) {
            escaped.push_back(value);
        } else {
            escaped.push_back('?');
        }
    }
    return escaped;
}

void warn(Diagnostics* diagnostics, Severity severity, DiagnosticCode code,
          std::string message, std::string layerPath = {}) {
    if (diagnostics != nullptr) {
        diagnostics->add(severity, code, std::move(message), 0,
                         std::move(layerPath));
    }
}

struct Settings {
    std::uint16_t version = 1;
    /// Output sample depth (1, 8, 16, or 32).
    std::uint16_t depth = 8;
    /// Document::header.depth, the depth of every decoded channel.
    std::uint16_t sourceDepth = 8;
    bool isPsb = false;
    bool convert = false;
    bool preserveUnknown = true;
    bool writeComposite = true;
    bool transparency = false;
    std::uint32_t maxDimension = kMaxDimensionPsd;
};

void validateRect(const Rect& rect, const Settings& settings,
                  std::string_view what, const std::string& layerPath) {
    const std::int64_t width =
        static_cast<std::int64_t>(rect.right) - rect.left;
    const std::int64_t height =
        static_cast<std::int64_t>(rect.bottom) - rect.top;
    if (width < 0 || height < 0) {
        fail(ErrorCode::Malformed,
             std::string(what) + " has negative dimensions" +
                 (layerPath.empty() ? "" : " in " + layerPath));
    }
    if (width > settings.maxDimension || height > settings.maxDimension) {
        fail(ErrorCode::Malformed,
             std::string(what) + " is " + std::to_string(width) + "x" +
                 std::to_string(height) + ", larger than the " +
                 std::to_string(settings.maxDimension) +
                 " pixel limit for this format" +
                 (layerPath.empty() ? "" : " in " + layerPath));
    }
}

struct Dimensions {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

[[nodiscard]] Dimensions expectedChannelDimensions(
    const Rect& layerRect, const std::optional<Mask>& mask,
    std::int16_t channelId) {
    const Rect* rect = nullptr;
    if (channelId == -2) {
        if (mask.has_value()) {
            rect = &mask->rect;
        }
    } else if (channelId == -3) {
        if (mask.has_value() && mask->hasReal) {
            rect = &mask->realRect;
        }
    } else {
        rect = &layerRect;
    }
    if (rect == nullptr) {
        return {};
    }
    const std::int64_t width =
        static_cast<std::int64_t>(rect->right) - rect->left;
    const std::int64_t height =
        static_cast<std::int64_t>(rect->bottom) - rect->top;
    if (width <= 0 || height <= 0) {
        return {};
    }
    return {static_cast<std::uint32_t>(width),
            static_cast<std::uint32_t>(height)};
}

/// Bytes one sample occupies in the model: 1 for depth 1 and 8, 2 for 16,
/// 4 for 32. A 1-bit sample is stored as one 0/1 byte, not as a packed bit.
[[nodiscard]] std::uint32_t modelBytesPerSample(std::uint16_t depth) {
    switch (depth) {
    case 1U:
    case 8U:
        return 1U;
    case 16U:
        return 2U;
    case 32U:
        return 4U;
    default:
        fail(ErrorCode::UnsupportedFeature,
             "unsupported sample depth " + std::to_string(depth) +
                 " (1, 8, 16, and 32-bit samples are supported)");
    }
}

[[nodiscard]] std::uint64_t modelPlaneBytes(const Dimensions& dimensions,
                                            std::uint16_t depth) {
    return static_cast<std::uint64_t>(dimensions.width) *
           static_cast<std::uint64_t>(dimensions.height) *
           modelBytesPerSample(depth);
}

/// Stored (on-disk, uncompressed) row size. A 1-bit row is padded to a byte
/// boundary.
[[nodiscard]] std::uint64_t storedRowBytes(std::uint32_t width,
                                           std::uint16_t depth) {
    if (depth == 1U) {
        return (static_cast<std::uint64_t>(width) + 7U) / 8U;
    }
    return static_cast<std::uint64_t>(width) * modelBytesPerSample(depth);
}

/// Whether WriteOptions::depth may be reached from a document depth.
[[nodiscard]] bool conversionSupported(std::uint16_t from, std::uint16_t to) {
    if (from == to) {
        return true;
    }
    if ((from == 8U && to == 16U) || (from == 16U && to == 8U)) {
        return true;
    }
    if (from == 32U && (to == 8U || to == 16U)) {
        return true;
    }
    // 1-bit samples have no defined rescale, and widening to 32 bits would
    // invent precision the source never had.
    return false;
}

[[nodiscard]] std::uint16_t loadBe16(const std::byte* data) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(detail::byteToU8(data[0])) << 8U) |
        static_cast<std::uint16_t>(detail::byteToU8(data[1])));
}

[[nodiscard]] std::uint32_t loadBe32(const std::byte* data) noexcept {
    return (static_cast<std::uint32_t>(detail::byteToU8(data[0])) << 24U) |
           (static_cast<std::uint32_t>(detail::byteToU8(data[1])) << 16U) |
           (static_cast<std::uint32_t>(detail::byteToU8(data[2])) << 8U) |
           static_cast<std::uint32_t>(detail::byteToU8(data[3]));
}

void storeBe16(std::byte* out, std::uint16_t value) noexcept {
    out[0] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    out[1] = static_cast<std::byte>(value & 0xFFU);
}

/// Round a normalized 32-bit sample to an integer of `max`. Values outside
/// [0, 1] clamp, so positive infinity becomes `max` and negative infinity
/// becomes 0; NaN becomes 0. The rounding is the one documented on
/// SampleConversion::Rescale.
[[nodiscard]] std::uint32_t scaleFloat(float value, std::uint32_t max) {
    if (std::isnan(value) || value <= 0.0F) {
        return 0U;
    }
    if (value >= 1.0F) {
        return max;
    }
    return static_cast<std::uint32_t>(
        std::floor(static_cast<double>(value) * static_cast<double>(max) +
                   0.5));
}

[[nodiscard]] std::vector<std::byte>
rescaleSamples(std::span<const std::byte> source, const Dimensions& dimensions,
               std::uint16_t from, std::uint16_t to) {
    const std::size_t count =
        static_cast<std::size_t>(dimensions.width) * dimensions.height;
    const std::size_t outBytes = modelBytesPerSample(to);
    std::vector<std::byte> output(count * outBytes);
    for (std::size_t index = 0; index < count; ++index) {
        if (from == 8U && to == 16U) {
            // Exact: 255 maps to 65535 and 0 to 0.
            const auto value = static_cast<std::uint16_t>(
                detail::byteToU8(source[index]) * 257U);
            storeBe16(output.data() + index * 2U, value);
        } else if (from == 16U && to == 8U) {
            // round(v * 255 / 65535), .5 up:
            // (v + 128) / 257 has the same value and the same tie rule.
            const std::uint16_t value = loadBe16(source.data() + index * 2U);
            output[index] = static_cast<std::byte>(
                (static_cast<std::uint32_t>(value) + 128U) / 257U);
        } else if (from == 32U && to == 16U) {
            const float value = std::bit_cast<float>(
                loadBe32(source.data() + index * 4U));
            storeBe16(output.data() + index * 2U,
                      static_cast<std::uint16_t>(scaleFloat(value, 65535U)));
        } else if (from == 32U && to == 8U) {
            const float value = std::bit_cast<float>(
                loadBe32(source.data() + index * 4U));
            output[index] =
                static_cast<std::byte>(scaleFloat(value, 255U));
        } else {
            fail(ErrorCode::UnsupportedFeature,
                 "no sample conversion is defined from " +
                     std::to_string(from) + "-bit to " + std::to_string(to) +
                     "-bit data");
        }
    }
    return output;
}

/// Pack one-\/zero samples into MSB-first bits, one row padded to a byte.
[[nodiscard]] std::vector<std::byte>
packBits1(std::span<const std::byte> samples, std::uint32_t width,
          std::uint32_t height, const std::string& scope) {
    if (static_cast<std::uint64_t>(samples.size()) !=
        static_cast<std::uint64_t>(width) * height) {
        fail(ErrorCode::Malformed,
             scope + " holds " + std::to_string(samples.size()) +
                 " samples, expected " +
                 std::to_string(static_cast<std::uint64_t>(width) * height));
    }
    const std::size_t rowBytes =
        static_cast<std::size_t>(storedRowBytes(width, 1U));
    std::vector<std::byte> output(rowBytes * height, std::byte{0});
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t value = detail::byteToU8(
                samples[static_cast<std::size_t>(y) * width + x]);
            if (value > 1U) {
                fail(ErrorCode::Malformed,
                     scope + " has a 1-bit sample value of " +
                         std::to_string(value) +
                         " (only 0 and 1 are defined); refusing to quantize "
                         "it silently");
            }
            if (value != 0U) {
                const std::size_t index =
                    static_cast<std::size_t>(y) * rowBytes + x / 8U;
                output[index] = static_cast<std::byte>(
                    detail::byteToU8(output[index]) |
                    static_cast<std::uint8_t>(0x80U >> (x % 8U)));
            }
        }
    }
    return output;
}

[[nodiscard]] std::vector<std::byte>
packBitsRow(std::span<const std::byte> row) {
    std::vector<std::byte> out;
    out.reserve(row.size() + row.size() / 128U + 1U);
    std::size_t position = 0;
    while (position < row.size()) {
        std::size_t run = 1;
        while (position + run < row.size() && run < 128U &&
               row[position + run] == row[position]) {
            ++run;
        }
        if (run >= 3U) {
            out.push_back(
                static_cast<std::byte>(1 - static_cast<int>(run)));
            out.push_back(row[position]);
            position += run;
            continue;
        }
        const std::size_t start = position;
        std::size_t literal = 0;
        while (position < row.size() && literal < 128U) {
            std::size_t nextRun = 1;
            while (position + nextRun < row.size() && nextRun < 128U &&
                   row[position + nextRun] == row[position]) {
                ++nextRun;
            }
            if (nextRun >= 3U) {
                break;
            }
            ++position;
            ++literal;
        }
        out.push_back(static_cast<std::byte>(literal - 1U));
        out.insert(out.end(), row.begin() +
                                  static_cast<std::ptrdiff_t>(start),
                   row.begin() +
                       static_cast<std::ptrdiff_t>(start + literal));
    }
    return out;
}

struct RlePayload {
    std::vector<std::byte> counts;
    std::vector<std::byte> rows;
};

[[nodiscard]] RlePayload
encodeRleRows(std::span<const std::byte> bytes, std::uint32_t width,
              std::uint32_t height, std::uint16_t depth, bool isPsb,
              const std::string& layerPath, std::int16_t channelId) {
    const std::uint64_t rowBytes = storedRowBytes(width, depth);
    if (static_cast<std::uint64_t>(bytes.size()) != rowBytes * height) {
        fail(ErrorCode::Malformed,
             "channel " + std::to_string(channelId) +
                 " sample data does not match its row layout" +
                 (layerPath.empty() ? "" : " in " + layerPath));
    }
    ByteWriter counts;
    ByteWriter rows;
    for (std::uint32_t y = 0; y < height; ++y) {
        const auto offset = static_cast<std::size_t>(y) *
                            static_cast<std::size_t>(rowBytes);
        const auto row = bytes.subspan(
            offset, static_cast<std::size_t>(rowBytes));
        const auto compressed = packBitsRow(row);
        if (isPsb) {
            if (static_cast<std::uint64_t>(compressed.size()) > UINT32_MAX) {
                fail(ErrorCode::UnsupportedFeature,
                     "an RLE row exceeds the PSB 32-bit row-count limit");
            }
            counts.u32(static_cast<std::uint32_t>(compressed.size()));
        } else {
            if (compressed.size() > UINT16_MAX) {
                fail(ErrorCode::UnsupportedFeature,
                     "an RLE row exceeds the PSD 16-bit row-count limit; use "
                     "raw compression or PSB output");
            }
            counts.u16(static_cast<std::uint16_t>(compressed.size()));
        }
        rows.raw(compressed);
    }
    return {counts.take(), rows.take()};
}

struct PreparedChannel {
    std::int16_t id = 0;
    std::vector<std::byte> stored; ///< compression field plus payload
};

/// Validate one model channel and produce the bytes the file stores for it
/// (compression field plus payload) at the output depth.
///
/// The transform is explicit and never implicit: samples are only rescaled
/// when WriteOptions::sampleConversion is Rescale, and the supported pairs are
/// documented on SampleConversion. A 1-bit output is packed MSB-first into
/// byte-padded rows; the model keeps one 0/1 byte per sample.
[[nodiscard]] std::vector<std::byte>
prepareSamples(const Channel& channel, const Dimensions& expected,
               const Settings& settings, std::string_view compressionScope,
               const std::string& layerPath) {
    const std::string scope = std::string(compressionScope) + " channel " +
                              std::to_string(channel.id);
    const std::string where = layerPath.empty() ? "" : " in " + layerPath;
    if (channel.data == nullptr) {
        fail(ErrorCode::Malformed,
             scope + " has no decoded sample data" + where);
    }
    const ChannelData& data = *channel.data;
    if (data.depth != settings.sourceDepth) {
        fail(ErrorCode::Malformed,
             scope + " holds " + std::to_string(data.depth) +
                 "-bit samples but the document depth is " +
                 std::to_string(settings.sourceDepth) +
                 "; the writer only converts the document depth" + where);
    }
    if (data.width != expected.width || data.height != expected.height) {
        fail(ErrorCode::Malformed,
             scope + " is " + std::to_string(data.width) + "x" +
                 std::to_string(data.height) + ", expected " +
                 std::to_string(expected.width) + "x" +
                 std::to_string(expected.height) + where);
    }
    const std::uint64_t expectedBytes =
        modelPlaneBytes(expected, data.depth);
    if (static_cast<std::uint64_t>(data.bytes.size()) != expectedBytes) {
        fail(ErrorCode::Malformed,
             scope + " holds " + std::to_string(data.bytes.size()) +
                 " sample bytes, expected " + std::to_string(expectedBytes) +
                 where);
    }
    if (settings.depth != data.depth && !settings.convert) {
        fail(ErrorCode::UnsupportedFeature,
             "converting " + scope + " from " + std::to_string(data.depth) +
                 "-bit to " + std::to_string(settings.depth) +
                 "-bit is not performed implicitly; set "
                 "WriteOptions::sampleConversion = SampleConversion::Rescale "
                 "to request it" +
                 where);
    }
    if (!conversionSupported(data.depth, settings.depth)) {
        fail(ErrorCode::UnsupportedFeature,
             "no sample conversion is defined from " +
                 std::to_string(data.depth) + "-bit to " +
                 std::to_string(settings.depth) + "-bit for " + scope +
                 where);
    }
    if (settings.depth == 1U) {
        return packBits1(
            std::span<const std::byte>(data.bytes), data.width, data.height,
            scope);
    }
    if (settings.depth == data.depth) {
        return std::vector<std::byte>(data.bytes.begin(), data.bytes.end());
    }
    return rescaleSamples(std::span<const std::byte>(data.bytes), expected,
                          data.depth, settings.depth);
}

#if !PSD_CORE_HAS_ZIP
/// ZIP channel encoding is deflate, so it needs the zlib that
/// PSD_CORE_ENABLE_ZIP=OFF removes. Refuse the request rather than store the
/// samples raw: the model declares the compression, and a file that disagrees
/// with the model would be a different document. Raw and RLE still write, so a
/// no-zlib build can produce and re-read a complete document.
[[noreturn]] void failZipWriteNotBuilt(std::uint16_t compression,
                                       std::string_view scope,
                                       const std::string& layerPath) {
    fail(ErrorCode::UnsupportedFeature,
         std::string(scope) + " uses " +
             compressionName(static_cast<Compression>(compression)) +
             " compression, but this psd-core build cannot write ZIP: it was "
             "built with PSD_CORE_ENABLE_ZIP=OFF (or zlib was unavailable). "
             "Select raw or RLE compression for it, or configure with "
             "-DPSD_CORE_ENABLE_ZIP=ON and zlib installed (or "
             "-DPSD_CORE_FETCH_ZLIB=ON)" +
             (layerPath.empty() ? std::string() : " in " + layerPath));
}
#endif

[[nodiscard]] PreparedChannel
prepareChannel(const Channel& channel, const Dimensions& expected,
               const Settings& settings, std::string_view compressionScope,
               const std::string& layerPath) {
    if (!detail::channelCompressionSupported(settings.depth,
                                              channel.compression)) {
        fail(ErrorCode::UnsupportedFeature,
             std::string(compressionScope) + " channel " +
                 std::to_string(channel.id) + " uses " +
                 compressionName(static_cast<Compression>(channel.compression)) +
                 " compression, which is not defined for " +
                 std::to_string(settings.depth) +
                 "-bit output (1-bit channels accept raw and RLE)" +
                 (layerPath.empty() ? "" : " in " + layerPath));
    }
    std::vector<std::byte> samples = prepareSamples(
        channel, expected, settings, compressionScope, layerPath);
    const std::uint32_t width = expected.width;
    const std::uint32_t height = expected.height;
    ByteWriter stored;
    stored.u16(channel.compression);
    if (channel.compression == 0U) {
        stored.raw(samples);
    } else if (channel.compression == 1U) {
        const RlePayload rle =
            encodeRleRows(std::span<const std::byte>(samples), width, height,
                          settings.depth, settings.isPsb, layerPath,
                          channel.id);
        stored.raw(rle.counts);
        stored.raw(rle.rows);
    } else {
#if PSD_CORE_HAS_ZIP
        stored.raw(detail::encodeZipChannel(
            std::span<const std::byte>(samples), width, height,
            settings.depth, channel.compression == 3U, 0));
#else
        // channelCompressionSupported() admits only 0-3, so this is a ZIP
        // channel in a build that has no deflate.
        failZipWriteNotBuilt(channel.compression,
                             std::string(compressionScope) + " channel " +
                                 std::to_string(channel.id),
                             layerPath);
#endif
    }
    if (!settings.isPsb) {
        requireU32(stored.size(), "layer channel");
    }
    return PreparedChannel{channel.id, stored.take()};
}

[[nodiscard]] bool hasChannel(const std::vector<Channel>& channels,
                              std::int16_t id) {
    for (const auto& channel : channels) {
        if (channel.id == id) {
            return true;
        }
    }
    return false;
}

void validateMaskAndChannels(const std::optional<Mask>& mask,
                             const std::vector<Channel>& channels,
                             const std::string& layerPath) {
    const bool hasUserMask = hasChannel(channels, -2);
    const bool hasRealMask = hasChannel(channels, -3);
    if (mask.has_value()) {
        if (!hasUserMask) {
            fail(ErrorCode::Malformed,
                 "layer mask is present but the layer has no user mask "
                 "channel (-2)" +
                     (layerPath.empty() ? "" : " in " + layerPath));
        }
        if (mask->hasReal && !hasRealMask) {
            fail(ErrorCode::Malformed,
                 "mask has real-mask parameters but the layer has no real "
                 "mask channel (-3)" +
                     (layerPath.empty() ? "" : " in " + layerPath));
        }
        if (!mask->hasReal && hasRealMask) {
            fail(ErrorCode::Malformed,
                 "real mask channel (-3) is present but the mask has no real "
                 "mask parameters" +
                     (layerPath.empty() ? "" : " in " + layerPath));
        }
    } else if (hasUserMask || hasRealMask) {
        fail(ErrorCode::Malformed,
             "layer has a mask channel but no mask data" +
                 (layerPath.empty() ? "" : " in " + layerPath));
    }
}

[[nodiscard]] std::vector<std::byte> buildMaskBlock(const Mask& mask,
                                                    const Settings& settings,
                                                    const std::string& path) {
    validateRect(mask.rect, settings, "mask", path);
    if (mask.hasReal) {
        validateRect(mask.realRect, settings, "real mask", path);
    }
    ByteWriter block;
    block.i32(mask.rect.top);
    block.i32(mask.rect.left);
    block.i32(mask.rect.bottom);
    block.i32(mask.rect.right);
    block.u8(mask.defaultColor);
    block.u8(mask.flags);
    if (mask.hasReal) {
        block.u8(mask.realFlags);
        block.u8(mask.realUserBackground);
        block.i32(mask.realRect.top);
        block.i32(mask.realRect.left);
        block.i32(mask.realRect.bottom);
        block.i32(mask.realRect.right);
    }
    block.raw(mask.extra);
    requireU32(block.size(), "layer mask data");
    return block.take();
}

[[nodiscard]] std::vector<std::byte>
buildPascalName(const std::string& name, Diagnostics* diagnostics,
                const std::string& layerPath, bool resourceName) {
    bool lossy = false;
    const std::string macRoman = detail::utf8ToMacRoman(name, &lossy);
    if (lossy) {
        warn(diagnostics, Severity::Warning,
             DiagnosticCode::UnrepresentableText,
             resourceName
                 ? "image resource name contains characters with no MacRoman "
                   "representation; '?' was substituted"
                 : "layer name contains characters with no MacRoman "
                   "representation; '?' was substituted in the Pascal name",
             layerPath);
    }
    if (macRoman.size() > 255U) {
        fail(ErrorCode::Malformed,
             (resourceName ? std::string("image resource name")
                           : std::string("layer name")) +
                 " encodes to " + std::to_string(macRoman.size()) +
                 " MacRoman bytes, exceeding the 255-byte Pascal limit" +
                 (layerPath.empty() ? "" : " in " + layerPath));
    }
    const std::size_t alignment = resourceName ? 2U : 4U;
    ByteWriter out;
    out.u8(static_cast<std::uint8_t>(macRoman.size()));
    if (!macRoman.empty()) {
        out.raw(std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(macRoman.data()),
            macRoman.size()));
    }
    const std::size_t consumed = 1U + macRoman.size();
    out.zeros((alignment - (consumed % alignment)) % alignment);
    return out.take();
}

void appendTag(ByteWriter& out, const std::array<char, 4>& signature,
               const std::array<char, 4>& key,
               std::span<const std::byte> data, bool isPsb, bool global) {
    out.fourcc(signature);
    out.fourcc(key);
    if (isPsb && isBigKey(key)) {
        out.u64(static_cast<std::uint64_t>(data.size()));
    } else {
        requireU32(data.size(),
                   "additional-info block '" + keyText(key) + "'");
        out.u32(static_cast<std::uint32_t>(data.size()));
    }
    out.raw(data);
    // Global tagged blocks are 4-byte aligned (and the PSB extensions follow
    // this too). Layer tagged blocks are concatenated without per-block
    // padding; the layer record's extra-data field is padded to an even size
    // once, at the end. Photoshop and psd-tools both read that layout.
    if (global) {
        out.zeros((4U - (data.size() % 4U)) % 4U);
    }
}

[[nodiscard]] const AdditionalInfo*
findDividerTag(const std::vector<AdditionalInfo>& tags) {
    for (const auto& tag : tags) {
        if (fourccEquals(tag.key, "lsct") || fourccEquals(tag.key, "lsdk")) {
            return &tag;
        }
    }
    return nullptr;
}

struct DividerTag {
    std::array<char, 4> key{{'l', 's', 'c', 't'}};
    std::vector<std::byte> data;
};

[[nodiscard]] DividerTag
buildDividerTag(const std::vector<AdditionalInfo>& source,
                SectionDivider divider,
                const std::array<char, 4>& blendMode, bool bounding) {
    DividerTag result;
    const AdditionalInfo* original = findDividerTag(source);
    if (original != nullptr) {
        result.key = original->key;
        result.data = original->data;
    }
    if (result.data.size() < 4U) {
        result.data.resize(4U, std::byte{0});
    }
    const auto type = static_cast<std::uint32_t>(divider);
    result.data[0] = static_cast<std::byte>((type >> 24U) & 0xFFU);
    result.data[1] = static_cast<std::byte>((type >> 16U) & 0xFFU);
    result.data[2] = static_cast<std::byte>((type >> 8U) & 0xFFU);
    result.data[3] = static_cast<std::byte>(type & 0xFFU);
    if (!bounding) {
        if (result.data.size() < 12U) {
            result.data.resize(12U, std::byte{0});
        }
        for (std::size_t index = 0; index < 4U; ++index) {
            result.data[4U + index] =
                static_cast<std::byte>(k8bim[index]);
            result.data[8U + index] =
                static_cast<std::byte>(blendMode[index]);
        }
    } else if (result.data.size() >= 12U) {
        bool hasBlendSignature = true;
        for (std::size_t index = 0; index < 4U; ++index) {
            if (result.data[4U + index] !=
                static_cast<std::byte>(k8bim[index])) {
                hasBlendSignature = false;
                break;
            }
        }
        if (hasBlendSignature) {
            for (std::size_t index = 0; index < 4U; ++index) {
                result.data[8U + index] =
                    static_cast<std::byte>(blendMode[index]);
            }
        }
    }
    return result;
}

[[nodiscard]] std::vector<std::byte>
buildLayerTags(const std::vector<AdditionalInfo>& source, bool bounding,
               SectionDivider divider,
               const std::array<char, 4>& blendMode, std::uint8_t fillOpacity,
               const std::string& unicodeName, std::int32_t psdId,
               const Settings& settings, Diagnostics* diagnostics,
               const std::string& layerPath) {
    ByteWriter out;
    if (divider != SectionDivider::None) {
        const DividerTag tag =
            buildDividerTag(source, divider, blendMode, bounding);
        appendTag(out, k8bim, tag.key, tag.data, settings.isPsb, false);
    }
    if (!unicodeName.empty()) {
        const detail::Utf16Text text = detail::utf8ToUtf16Be(unicodeName);
        if (!text.clean) {
            warn(diagnostics, Severity::Warning,
                 DiagnosticCode::UnrepresentableText,
                 "layer name is not valid UTF-8; U+FFFD was substituted in the "
                 "luni block",
                 layerPath);
        }
        ByteWriter data;
        data.u32(text.codeUnits);
        data.raw(text.bytes);
        appendTag(out, k8bim, {'l', 'u', 'n', 'i'}, data.bytes(),
                  settings.isPsb, false);
    }
    if (!bounding && psdId >= 0) {
        ByteWriter data;
        data.u32(static_cast<std::uint32_t>(psdId));
        appendTag(out, k8bim, {'l', 'y', 'i', 'd'}, data.bytes(),
                  settings.isPsb, false);
    }
    if (fillOpacity != 255U) {
        // psd-tools and Photoshop write the fill-opacity byte as "B3x"
        // (one value plus three zero pad bytes) even though the byte is the
        // only documented field. Match that layout so ByteElement readers do
        // not have to fall back to a short read.
        const std::array<std::byte, 4> data{
            {static_cast<std::byte>(fillOpacity), std::byte{0},
             std::byte{0}, std::byte{0}}};
        appendTag(out, k8bim, {'i', 'O', 'p', 'a'},
                  std::span<const std::byte>(data), settings.isPsb, false);
    }

    for (const auto& tag : source) {
        const bool interpreted = isInterpretedLayerKey(tag.key);
        const bool boundingId =
            bounding && fourccEquals(tag.key, "lyid");
        if (interpreted && !boundingId) {
            continue;
        }
        if (!settings.preserveUnknown) {
            warn(diagnostics, Severity::Warning,
                 DiagnosticCode::PreservationDropped,
                 "layer additional-info block '" + keyText(tag.key) +
                     "' was dropped because preserveUnknown is false",
                 layerPath);
            continue;
        }
        if (!isTagSignature(tag.signature)) {
            fail(ErrorCode::Malformed,
                 "layer additional-info block '" + keyText(tag.key) +
                     "' has unsupported signature '" +
                     keyText(tag.signature) + "'" +
                     (layerPath.empty() ? "" : " in " + layerPath));
        }
        appendTag(out, tag.signature, tag.key, tag.data, settings.isPsb, false);
    }
    return out.take();
}

struct RecordRef {
    const Layer* layer = nullptr;
    const GroupSection* section = nullptr;
    bool bounding = false;
    std::string path;
};

void flattenLayers(const std::vector<Layer>& layers,
                   const std::string& parentPath,
                   std::vector<RecordRef>& out, std::uint32_t depth) {
    for (const auto& layer : layers) {
        if (depth > kMaxLayerDepth) {
            fail(ErrorCode::UnsupportedFeature,
                 "group nesting is deeper than the supported " +
                     std::to_string(kMaxLayerDepth) +
                     " levels; flatten the group tree before writing");
        }
        std::string display = layer.displayName();
        if (display.empty()) {
            display = "<unnamed>";
        }
        const std::string path = truncatePath(
            parentPath.empty() ? display : parentPath + "/" + display);
        if (layer.kind == LayerKind::Group) {
            out.push_back(RecordRef{
                &layer,
                layer.groupSection.has_value() ? &*layer.groupSection : nullptr,
                true, path});
            flattenLayers(layer.children, path, out, depth + 1U);
            out.push_back(RecordRef{&layer, nullptr, false, path});
        } else {
            if (!layer.children.empty()) {
                fail(ErrorCode::Malformed,
                     "non-group layer '" + path + "' has group children");
            }
            if (layer.divider != SectionDivider::None) {
                fail(ErrorCode::Malformed,
                     "non-group layer '" + path +
                         "' carries a section divider");
            }
            out.push_back(RecordRef{&layer, nullptr, false, path});
        }
    }
}

struct PreparedRecord {
    Rect rect;
    std::vector<PreparedChannel> channels;
    std::array<char, 4> blendMode{{'n', 'o', 'r', 'm'}};
    std::uint8_t opacity = 255;
    std::uint8_t clipping = 0;
    std::uint8_t flags = 0;
    std::vector<std::byte> maskBlock;
    std::vector<std::byte> blendingRanges;
    std::vector<std::byte> namePascal;
    std::vector<std::byte> tags;
};

[[nodiscard]] PreparedRecord
prepareRecord(const RecordRef& ref, const Settings& settings,
              Diagnostics* diagnostics) {
    const Layer* layer = ref.layer;
    const GroupSection* section = ref.section;

    Rect rect;
    std::string name;
    std::string unicodeName;
    const std::vector<Channel>* channels = nullptr;
    std::optional<Mask> mask;
    bool hasMask = false;
    std::array<char, 4> blendMode{{'n', 'o', 'r', 'm'}};
    std::uint8_t opacity = 255;
    std::uint8_t fillOpacity = 255;
    std::uint8_t clipping = 0;
    std::uint8_t flags = 0;
    std::vector<std::byte> blendingRanges;
    const std::vector<AdditionalInfo>* sourceTags = nullptr;
    SectionDivider divider = SectionDivider::None;
    std::int32_t psdId = -1;

    if (ref.bounding) {
        divider = SectionDivider::Bounding;
        if (section != nullptr) {
            rect = section->rect;
            name = section->name;
            unicodeName = section->unicodeName;
            channels = &section->channels;
            mask = section->mask;
            hasMask = section->mask.has_value();
            blendMode = section->blendMode;
            opacity = section->opacity;
            fillOpacity = section->fillOpacity;
            clipping = section->clipping;
            flags = section->flags;
            blendingRanges = section->blendingRanges;
            sourceTags = &section->additionalInfo;
        } else {
            rect = layer->rect;
            // Synthesize only the Pascal name. A luni block with this
            // placeholder would outlive the closing record's empty unicode
            // name and change the group's display name on read-back.
            name = "</Layer group>";
            unicodeName.clear();
            blendMode = {'n', 'o', 'r', 'm'};
        }
    } else {
        rect = layer->rect;
        name = layer->name;
        unicodeName = layer->unicodeName;
        channels = &layer->channels;
        mask = layer->mask;
        hasMask = layer->mask.has_value();
        blendMode = layer->blendMode;
        opacity = layer->opacity;
        fillOpacity = layer->fillOpacity;
        clipping = layer->clipping;
        flags = layer->flags;
        blendingRanges = layer->blendingRanges;
        sourceTags = &layer->additionalInfo;
        psdId = layer->psdId;
        if (layer->kind == LayerKind::Group) {
            divider = layer->divider == SectionDivider::ClosedFolder
                          ? SectionDivider::ClosedFolder
                          : SectionDivider::OpenFolder;
        }
    }

    validateRect(rect, settings,
                 ref.bounding ? "group bounding rectangle" : "layer rectangle",
                 ref.path);
    if (hasMask) {
        validateRect(mask->rect, settings, "layer mask rectangle", ref.path);
        if (mask->hasReal) {
            validateRect(mask->realRect, settings, "real mask rectangle",
                         ref.path);
        }
    }

    static const std::vector<Channel> kNoChannels;
    const std::vector<Channel>& channelList =
        channels != nullptr ? *channels : kNoChannels;

    validateMaskAndChannels(mask, channelList, ref.path);

    if (!ref.bounding) {
        if (psdId < -1) {
            fail(ErrorCode::Malformed,
                 "layer '" + ref.path + "' has invalid layer id " +
                     std::to_string(psdId) + " (-1 means absent)");
        }
        if (layer->kind == LayerKind::Pixel && !rect.empty() &&
            channelList.empty()) {
            fail(ErrorCode::Malformed,
                 "pixel layer '" + ref.path + "' has no channel data");
        }
        if (layer->kind != LayerKind::Pixel &&
            layer->kind != LayerKind::Group &&
            layer->kind != LayerKind::Unknown) {
            if (!settings.preserveUnknown) {
                fail(ErrorCode::UnsupportedFeature,
                     "writing a " +
                         std::string(layerKindName(layer->kind)) +
                         " layer requires preserveUnknown=true because its "
                         "typed additional-info blocks are not regenerated: '" +
                         ref.path + "'");
            }
            warn(diagnostics, Severity::Info, DiagnosticCode::UnsupportedFeature,
                 std::string("layer kind '") + layerKindName(layer->kind) +
                     "' is preserved structurally through raw additional-info "
                     "blocks; typed semantics are not regenerated",
                 ref.path);
        }
    }

    PreparedRecord prepared;
    prepared.rect = rect;
    prepared.blendMode = blendMode;
    prepared.opacity = opacity;
    prepared.clipping = clipping;
    prepared.flags = flags;

    if (channelList.size() > kMaxChannels) {
        fail(ErrorCode::Malformed,
             "layer '" + ref.path + "' has " +
                 std::to_string(channelList.size()) +
                 " channels; PSD/PSB allows at most " +
                 std::to_string(kMaxChannels));
    }
    for (std::size_t index = 0; index < channelList.size(); ++index) {
        const Channel& channel = channelList[index];
        for (std::size_t previous = 0; previous < index; ++previous) {
            if (channelList[previous].id == channel.id) {
                fail(ErrorCode::Malformed,
                     "layer '" + ref.path + "' has duplicate channel id " +
                         std::to_string(channel.id));
            }
        }
        const Dimensions expected =
            expectedChannelDimensions(rect, mask, channel.id);
        prepared.channels.push_back(prepareChannel(
            channel, expected, settings, "layer", ref.path));
    }

    if (hasMask) {
        prepared.maskBlock = buildMaskBlock(*mask, settings, ref.path);
    }
    prepared.blendingRanges = blendingRanges;
    requireU32(prepared.blendingRanges.size(), "blending ranges data");

    prepared.namePascal =
        buildPascalName(name, diagnostics, ref.path, false);

    static const std::vector<AdditionalInfo> kNoTags;
    const std::vector<AdditionalInfo>& tagList =
        sourceTags != nullptr ? *sourceTags : kNoTags;
    prepared.tags = buildLayerTags(
        tagList, ref.bounding, divider, blendMode, fillOpacity, unicodeName,
        psdId, settings, diagnostics, ref.path);
    return prepared;
}

void writeLayerRecord(ByteWriter& out, const PreparedRecord& record,
                      bool isPsb) {
    out.i32(record.rect.top);
    out.i32(record.rect.left);
    out.i32(record.rect.bottom);
    out.i32(record.rect.right);
    out.u16(static_cast<std::uint16_t>(record.channels.size()));
    for (const auto& channel : record.channels) {
        out.i16(channel.id);
        if (isPsb) {
            out.u64(static_cast<std::uint64_t>(channel.stored.size()));
        } else {
            writeLength32(out, channel.stored.size(), "layer channel");
        }
    }
    out.fourcc(k8bim);
    out.fourcc(record.blendMode);
    out.u8(record.opacity);
    out.u8(record.clipping);
    out.u8(record.flags);
    out.u8(0);

    ByteWriter extra;
    if (record.maskBlock.empty()) {
        extra.u32(0);
    } else {
        writeLength32(extra, record.maskBlock.size(), "layer mask data");
        extra.raw(record.maskBlock);
    }
    writeLength32(extra, record.blendingRanges.size(),
                  "layer blending ranges");
    extra.raw(record.blendingRanges);
    extra.raw(record.namePascal);
    extra.raw(record.tags);
    if ((extra.size() % 2U) != 0U) {
        extra.u8(0);
    }
    writeLength32(out, extra.size(), "layer record extra data");
    out.append(extra);
}

[[nodiscard]] std::vector<std::byte>
buildLayerInfo(const std::vector<RecordRef>& records, const Settings& settings,
               Diagnostics* diagnostics) {
    std::vector<PreparedRecord> prepared;
    prepared.reserve(records.size());
    for (const auto& ref : records) {
        prepared.push_back(prepareRecord(ref, settings, diagnostics));
    }

    ByteWriter info;
    const auto count = static_cast<std::int16_t>(records.size());
    info.i16(settings.transparency ? static_cast<std::int16_t>(-count)
                                   : count);
    for (const auto& record : prepared) {
        writeLayerRecord(info, record, settings.isPsb);
    }
    for (const auto& record : prepared) {
        for (const auto& channel : record.channels) {
            info.raw(channel.stored);
        }
    }
    if ((info.size() % 4U) != 0U) {
        info.zeros(4U - (info.size() % 4U));
    }
    if (!settings.isPsb) {
        requireU32(info.size(), "layer info section");
    }
    return info.take();
}

void writeGlobalTags(const Document& document, const Settings& settings,
                     Diagnostics* diagnostics,
                     const std::vector<std::byte>* layerBlock,
                     std::array<char, 4> layerKey, ByteWriter& body) {
    if (layerBlock != nullptr && !layerBlock->empty()) {
        appendTag(body, k8bim, layerKey, *layerBlock, settings.isPsb, true);
    }
    for (const auto& tag : document.globalAdditionalInfo) {
        if (isRegeneratedGlobalKey(tag.key)) {
            continue;
        }
        if (!settings.preserveUnknown) {
            warn(diagnostics, Severity::Warning,
                 DiagnosticCode::PreservationDropped,
                 "global additional-info block '" + keyText(tag.key) +
                     "' was dropped because preserveUnknown is false");
            continue;
        }
        if (!isTagSignature(tag.signature)) {
            fail(ErrorCode::Malformed,
                 "global additional-info block '" + keyText(tag.key) +
                     "' has unsupported signature '" +
                     keyText(tag.signature) + "'");
        }
        appendTag(body, tag.signature, tag.key, tag.data, settings.isPsb,
                  true);
    }
}

[[nodiscard]] std::vector<std::byte>
buildLayerAndMask(const Document& document, const Settings& settings,
                  Diagnostics* diagnostics) {
    std::vector<RecordRef> records;
    flattenLayers(document.layers, {}, records, 1U);
    if (records.size() >
        static_cast<std::size_t>(kMaxLayerRecords)) {
        fail(ErrorCode::UnsupportedFeature,
             "document has " + std::to_string(records.size()) +
                 " serialized layer records (including group bounds); PSD/PSB "
                 "layer counts are limited to " +
                 std::to_string(kMaxLayerRecords));
    }

    std::vector<std::byte> layerInfo;
    if (!records.empty()) {
        layerInfo = buildLayerInfo(records, settings, diagnostics);
    }

    // Photoshop stores 16- and 32-bit layer records in an Lr16/Lr32 tagged
    // block and leaves the untagged layer info section empty. The reader
    // accepts either location; writing the documented one keeps the output
    // readable by Photoshop as well as psd-tools.
    const bool taggedLayerInfo =
        settings.depth == 16U || settings.depth == 32U;
    ByteWriter body;
    if (taggedLayerInfo) {
        writeLength(body, 0, settings.isPsb, "layer info section");
    } else if (layerInfo.empty()) {
        writeLength(body, 0, settings.isPsb, "layer info section");
    } else {
        writeLength(body, layerInfo.size(), settings.isPsb,
                    "layer info section");
        body.raw(layerInfo);
    }

    writeLength32(body, document.globalLayerMaskInfo.size(),
                  "global layer mask data");
    body.raw(document.globalLayerMaskInfo);

    const bool useTaggedLayerInfo =
        taggedLayerInfo && !layerInfo.empty();
    const std::array<char, 4> layerKey =
        settings.depth == 32U ? std::array<char, 4>{'L', 'r', '3', '2'}
                              : std::array<char, 4>{'L', 'r', '1', '6'};
    writeGlobalTags(document, settings, diagnostics,
                    useTaggedLayerInfo ? &layerInfo : nullptr, layerKey,
                    body);

    if (!settings.isPsb) {
        requireU32(body.size(), "layer and mask section");
    }
    return body.take();
}

void writeResourceBlock(ByteWriter& out, const ResourceBlock& resource,
                        Diagnostics* diagnostics) {
    if (!isResourceSignature(resource.signature)) {
        fail(ErrorCode::Malformed,
             "image resource " + std::to_string(resource.id) +
                 " has unsupported signature '" +
                 keyText(resource.signature) + "'");
    }
    out.fourcc(resource.signature);
    out.u16(resource.id);
    const std::vector<std::byte> name =
        buildPascalName(resource.name, diagnostics, {}, true);
    out.raw(name);
    writeLength32(out, resource.data.size(), "image resource data");
    out.raw(resource.data);
    if ((resource.data.size() % 2U) != 0U) {
        out.u8(0);
    }
}

[[nodiscard]] std::int32_t fixedFromDouble(double value,
                                           std::string_view what) {
    if (!std::isfinite(value)) {
        fail(ErrorCode::Malformed,
             std::string(what) + " is not a finite number");
    }
    const double scaled = std::round(value * 65536.0);
    constexpr double kMin =
        static_cast<double>(std::numeric_limits<std::int32_t>::min());
    constexpr double kMax =
        static_cast<double>(std::numeric_limits<std::int32_t>::max());
    if (scaled < kMin || scaled > kMax) {
        fail(ErrorCode::Malformed,
             std::string(what) + " is outside the 16.16 fixed-point range");
    }
    return static_cast<std::int32_t>(scaled);
}

[[nodiscard]] std::vector<std::byte>
resolutionResourceData(const Resolution& resolution) {
    ByteWriter data;
    data.i32(fixedFromDouble(resolution.horizontal, "horizontal resolution"));
    data.u16(resolution.horizontalUnit);
    data.u16(resolution.widthUnit);
    data.i32(fixedFromDouble(resolution.vertical, "vertical resolution"));
    data.u16(resolution.verticalUnit);
    data.u16(resolution.heightUnit);
    return data.take();
}

[[nodiscard]] std::vector<std::byte>
buildImageResources(const Document& document, const Settings& settings,
                    Diagnostics* diagnostics) {
    ByteWriter body;
    bool wroteResolution = false;
    for (const auto& resource : document.imageResources) {
        if (resource.id == 1005U) {
            wroteResolution = true;
            if (document.resolution.has_value()) {
                const std::vector<std::byte> data =
                    resolutionResourceData(*document.resolution);
                ResourceBlock generated;
                generated.signature = resource.signature;
                generated.id = resource.id;
                generated.name = resource.name;
                generated.data = data;
                writeResourceBlock(body, generated, diagnostics);
            } else {
                writeResourceBlock(body, resource, diagnostics);
            }
        } else if (resource.id == 1039U || settings.preserveUnknown) {
            writeResourceBlock(body, resource, diagnostics);
        } else {
            warn(diagnostics, Severity::Warning,
                 DiagnosticCode::PreservationDropped,
                 "image resource " + std::to_string(resource.id) +
                     " is not interpreted and was dropped because "
                     "preserveUnknown is false");
        }
    }
    if (document.resolution.has_value() && !wroteResolution) {
        ResourceBlock generated;
        generated.signature = k8bim;
        generated.id = 1005U;
        generated.name.clear();
        generated.data = resolutionResourceData(*document.resolution);
        writeResourceBlock(body, generated, diagnostics);
    }
    requireU32(body.size(), "image resources section");
    return body.take();
}

void writeComposite(ByteWriter& out, const Document& document,
                    const Settings& settings) {
    if (!settings.writeComposite) {
        return;
    }
    if (document.composite == nullptr) {
        fail(ErrorCode::NotImplemented,
             "writeComposite is true but Document::composite is null; supply "
             "the merged image data or set writeComposite=false");
    }
    const ImageData& image = *document.composite;
    const std::uint16_t compression = image.compression;
    if (!detail::channelCompressionSupported(settings.depth, compression)) {
        fail(ErrorCode::UnsupportedFeature,
             std::string("merged image uses ") +
                 compressionName(static_cast<Compression>(compression)) +
                 " compression, which is not defined for " +
                 std::to_string(settings.depth) +
                 "-bit output (1-bit channels accept raw and RLE)");
    }
    if (image.channels.size() !=
        static_cast<std::size_t>(document.header.channels)) {
        fail(ErrorCode::Malformed,
             "merged image has " + std::to_string(image.channels.size()) +
                 " channels but the header declares " +
                 std::to_string(document.header.channels));
    }
    const std::vector<std::int16_t> expectedIds =
        psd::compositeChannelIds(document.header);
    const Dimensions dimensions{document.header.width,
                                document.header.height};
    std::vector<std::vector<std::byte>> planes;
    planes.reserve(image.channels.size());
    for (std::size_t index = 0; index < image.channels.size(); ++index) {
        if (image.channels[index].id != expectedIds[index]) {
            fail(ErrorCode::Malformed,
                 "composite channel " + std::to_string(index) +
                     " has id " + std::to_string(image.channels[index].id) +
                     ", expected " + std::to_string(expectedIds[index]) +
                     " for this header");
        }
        planes.push_back(prepareSamples(
            image.channels[index], dimensions, settings,
            std::string("composite channel ") + std::to_string(index) + " (id " +
                std::to_string(image.channels[index].id) + ")",
            {}));
    }

    out.u16(compression);
    if (compression == 0U) {
        for (const auto& plane : planes) {
            out.raw(plane);
        }
        return;
    }
    if (compression == 1U) {
        std::vector<RlePayload> encoded;
        encoded.reserve(planes.size());
        for (std::size_t index = 0; index < planes.size(); ++index) {
            encoded.push_back(encodeRleRows(
                std::span<const std::byte>(planes[index]),
                document.header.width, document.header.height, settings.depth,
                settings.isPsb, "composite",
                image.channels[index].id));
        }
        for (const auto& payload : encoded) {
            out.raw(payload.counts);
        }
        for (const auto& payload : encoded) {
            out.raw(payload.rows);
        }
        return;
    }

#if PSD_CORE_HAS_ZIP
    // One zlib stream covering every plane: the framing psd-tools writes and
    // the reader prefers. Prediction runs over height * channels rows, and
    // because each plane starts on a row boundary that is identical to
    // filtering every plane separately.
    ByteWriter joined;
    for (const auto& plane : planes) {
        joined.raw(plane);
    }
    std::vector<std::byte> stream = joined.take();
    if (compression == 3U) {
        detail::applyZipPrediction(
            std::span<std::byte>(stream), document.header.width,
            static_cast<std::uint64_t>(document.header.height) *
                image.channels.size(),
            settings.depth, 0);
    }
    out.raw(detail::encodeZlibStream(stream, 0, "merged composite ZIP data"));
#else
    // channelCompressionSupported() rejects codes above 3, so the merged image
    // is asking for ZIP in a build that has no deflate.
    failZipWriteNotBuilt(compression, "the merged image", {});
#endif
}

[[nodiscard]] Settings validateDocument(const Document& document,
                                        const WriteOptions& options) {
    Settings settings;
    settings.version = options.version;
    settings.isPsb = options.version == 2U;
    settings.preserveUnknown = options.preserveUnknown;
    settings.writeComposite = options.writeComposite;
    settings.maxDimension =
        settings.isPsb ? kMaxDimensionPsb : kMaxDimensionPsd;

    if (options.version != 1U && options.version != 2U) {
        fail(ErrorCode::UnsupportedVersion,
             "output version " + std::to_string(options.version) +
                 " is not supported (expected 1 = PSD or 2 = PSB)");
    }
    const Header& header = document.header;
    if (header.version != 1U && header.version != 2U) {
        fail(ErrorCode::InvalidHeader,
             "document header version " + std::to_string(header.version) +
                 " is not 1 or 2");
    }
    if (!isKnownColorMode(header.colorMode)) {
        fail(ErrorCode::UnsupportedFeature,
             "unknown color mode " + std::to_string(header.colorMode) +
                 " (the PSD specification defines 0 = bitmap, 1 = grayscale, "
                 "2 = indexed, 3 = RGB, 4 = CMYK, 7 = multichannel, "
                 "8 = duotone, 9 = Lab)");
    }
    if (!colorModeAllowsDepth(header.mode(), header.depth)) {
        fail(ErrorCode::InvalidHeader,
             std::string("writing color mode '") +
                 colorModeName(header.mode()) + "' at " +
                 std::to_string(header.depth) +
                 "-bit is not defined: bitmap documents store 1-bit samples, "
                 "indexed documents store 8-bit palette indices, and the "
                 "other modes store 8, 16, or 32-bit samples");
    }
    if (header.width == 0U || header.height == 0U ||
        header.width > settings.maxDimension ||
        header.height > settings.maxDimension) {
        fail(ErrorCode::InvalidHeader,
             "invalid canvas size " + std::to_string(header.width) + "x" +
                 std::to_string(header.height) + " (1.." +
                 std::to_string(settings.maxDimension) +
                 " for this format)");
    }
    if (header.channels == 0U || header.channels > kMaxChannels) {
        fail(ErrorCode::InvalidHeader,
             "invalid channel count " + std::to_string(header.channels) +
                 " (PSD/PSB allows 1.." + std::to_string(kMaxChannels) + ")");
    }
    if (header.channels < header.colorChannels()) {
        fail(ErrorCode::InvalidHeader,
             "channel count " + std::to_string(header.channels) +
                 " is smaller than the " +
                 std::to_string(header.colorChannels()) +
                 " color channels required by the mode");
    }
    const std::uint16_t outputDepth =
        options.depth == 0U ? header.depth : options.depth;
    settings.sourceDepth = header.depth;
    settings.depth = outputDepth;
    settings.convert = options.sampleConversion == SampleConversion::Rescale;
    if (!colorModeAllowsDepth(header.mode(), outputDepth)) {
        fail(ErrorCode::UnsupportedFeature,
             "cannot write color mode '" +
                 std::string(colorModeName(header.mode())) + "' at " +
                 std::to_string(outputDepth) +
                 "-bit: bitmap documents store 1-bit samples, indexed "
                 "documents store 8-bit palette indices, and the other modes "
                 "store 8, 16, or 32-bit samples");
    }
    if (outputDepth != header.depth) {
        if (!settings.convert) {
            fail(ErrorCode::UnsupportedFeature,
                 "depth conversion from " + std::to_string(header.depth) +
                     "-bit to " + std::to_string(outputDepth) +
                     "-bit is not performed implicitly; set "
                     "WriteOptions::sampleConversion = "
                     "SampleConversion::Rescale to request it");
        }
        if (!conversionSupported(header.depth, outputDepth)) {
            fail(ErrorCode::UnsupportedFeature,
                 "no sample conversion is defined from " +
                     std::to_string(header.depth) + "-bit to " +
                     std::to_string(outputDepth) +
                     "-bit (8 <-> 16 and 32 -> 8/16 are supported)");
        }
    }
    if (header.mode() == ColorMode::Indexed &&
        document.colorModeData.size() < 768U) {
        fail(ErrorCode::Malformed,
             "indexed document needs a 768-byte color table in "
             "Document::colorModeData (256 red, 256 green, 256 blue bytes); "
             "it holds " +
                 std::to_string(document.colorModeData.size()) + " bytes");
    }

    settings.transparency =
        document.mergedTransparency ||
        header.channels > header.colorChannels();
    if (settings.transparency &&
        header.channels <= header.colorChannels()) {
        fail(ErrorCode::Malformed,
             "mergedTransparency is set but the header has no alpha channel");
    }
    if (document.colorModeData.size() > UINT32_MAX) {
        fail(ErrorCode::UnsupportedFeature,
             "color mode data exceeds the PSD 32-bit length limit");
    }
    if (document.globalLayerMaskInfo.size() > UINT32_MAX) {
        fail(ErrorCode::UnsupportedFeature,
             "global layer mask data exceeds the PSD 32-bit length limit");
    }
    return settings;
}

void reportColorModeDataOnWrite(const Document& document,
                                Diagnostics* diagnostics) {
    if (diagnostics == nullptr) {
        return;
    }
    const ColorMode mode = document.header.mode();
    const std::size_t size = document.colorModeData.size();
    if (mode == ColorMode::Duotone) {
        diagnostics->add(
            Severity::Info, DiagnosticCode::UnsupportedColorMode,
            "duotone ink and tone-curve data (" + std::to_string(size) +
                " bytes) is written verbatim from Document::colorModeData; "
                "it is not interpreted");
    } else if (mode == ColorMode::Indexed && size > 768U) {
        diagnostics->add(
            Severity::Info, DiagnosticCode::InvalidValue,
            std::to_string(size - 768U) +
                " bytes after the 768-byte indexed color table are written "
                "verbatim");
    } else if (mode != ColorMode::Indexed && size != 0U) {
        diagnostics->add(
            Severity::Info, DiagnosticCode::UnsupportedColorMode,
            "color mode data of " + std::to_string(size) +
                " bytes is written verbatim and is not interpreted for " +
                std::string(colorModeName(mode)) + " mode");
    }
}

[[nodiscard]] std::vector<std::byte>
encodeDocument(const Document& document, const WriteOptions& options,
               Diagnostics* diagnostics) {
    const Settings settings = validateDocument(document, options);
    reportColorModeDataOnWrite(document, diagnostics);
    const Header& header = document.header;

    ByteWriter file;
    file.fourcc({'8', 'B', 'P', 'S'});
    file.u16(settings.version);
    file.zeros(6);
    file.u16(header.channels);
    file.u32(header.height);
    file.u32(header.width);
    file.u16(settings.depth);
    file.u16(header.colorMode);

    writeLength32(file, document.colorModeData.size(), "color mode data");
    file.raw(document.colorModeData);

    const std::vector<std::byte> resources =
        buildImageResources(document, settings, diagnostics);
    writeLength32(file, resources.size(), "image resources section");
    file.raw(resources);

    const std::vector<std::byte> layerAndMask =
        buildLayerAndMask(document, settings, diagnostics);
    writeLength(file, layerAndMask.size(), settings.isPsb,
                "layer and mask section");
    file.raw(layerAndMask);

    writeComposite(file, document, settings);
    return file.take();
}

void writeAll(std::ostream& output, const std::vector<std::byte>& bytes) {
    if (bytes.empty()) {
        return;
    }
    if (bytes.size() >
        static_cast<std::size_t>(
            std::numeric_limits<std::streamsize>::max())) {
        fail(ErrorCode::IoError, "serialized document is too large for a stream");
    }
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!output) {
        fail(ErrorCode::IoError, "failed to write the serialized document");
    }
}

void writePath(const std::filesystem::path& path,
               const std::vector<std::byte>& bytes) {
    std::filesystem::path temporary = path;
    temporary += ".psd-core-tmp";
    std::error_code error;
    for (int attempt = 0;
         attempt < 1024 && std::filesystem::exists(temporary, error);
         ++attempt) {
        temporary = path;
        temporary += ".psd-core-tmp." + std::to_string(attempt);
    }

    {
        std::ofstream output(temporary,
                             std::ios::binary | std::ios::trunc);
        if (!output) {
            std::filesystem::remove(temporary, error);
            fail(ErrorCode::IoError,
                 "cannot create a temporary file next to " + path.string());
        }
        if (!bytes.empty()) {
            if (bytes.size() >
                static_cast<std::size_t>(
                    std::numeric_limits<std::streamsize>::max())) {
                output.close();
                std::filesystem::remove(temporary, error);
                fail(ErrorCode::IoError,
                     "serialized document is too large for the filesystem");
            }
            output.write(reinterpret_cast<const char*>(bytes.data()),
                         static_cast<std::streamsize>(bytes.size()));
        }
        output.close();
        if (!output) {
            std::filesystem::remove(temporary, error);
            fail(ErrorCode::IoError,
                 "failed to write the serialized document to " +
                     temporary.string());
        }
    }

    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        fail(ErrorCode::IoError,
             "cannot replace " + path.string() + ": " +
                 error.message());
    }
}

template <typename Function>
[[nodiscard]] Result<void> guarded(Function&& function) {
    try {
        function();
        return Result<void>();
    } catch (const ParseError& error) {
        return Result<void>(
            Status::failure(error.code(), error.what(), error.offset()));
    } catch (const std::bad_alloc&) {
        return Result<void>(Status::failure(
            ErrorCode::MemoryBudgetExceeded,
            "allocation failed while serializing the document", 0));
    } catch (const std::exception& error) {
        return Result<void>(
            Status::failure(ErrorCode::Malformed, error.what(), 0));
    } catch (...) {
        return Result<void>(
            Status::failure(ErrorCode::Malformed, "unknown write failure",
                            0));
    }
}

} // namespace

Result<void> write(const Document& document, const WriteOptions& options,
                   std::ostream& output, Diagnostics* diagnostics) {
    return guarded([&]() {
        const std::vector<std::byte> bytes =
            encodeDocument(document, options, diagnostics);
        writeAll(output, bytes);
    });
}

Result<void> write(const Document& document, const WriteOptions& options,
                   const std::filesystem::path& path,
                   Diagnostics* diagnostics) {
    return guarded([&]() {
        const std::vector<std::byte> bytes =
            encodeDocument(document, options, diagnostics);
        writePath(path, bytes);
    });
}

} // namespace psd
