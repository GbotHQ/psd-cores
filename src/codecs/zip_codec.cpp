// SPDX-License-Identifier: BSD-2-Clause
#include "codecs/zip_codec.h"

#include "codecs/channel_codec.h"
#include "reader/byte_reader.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>

namespace psd::detail {
namespace {

/// zlib's avail_in/avail_out counters are uInt (32-bit). Feed larger payloads
/// and outputs through windows no larger than this so the conversion cannot
/// truncate. The value is arbitrary and only affects how often the loop feeds
/// zlib for channels above 64 MiB.
constexpr std::size_t kZlibWindow = 64U * 1024U * 1024U;

/// Owns zlib's inflate state so an exception cannot leak it.
class InflateState {
public:
    explicit InflateState(std::uint64_t offset, std::string_view what) {
        if (inflateInit(&stream_) != Z_OK) {
            throw ParseError(ErrorCode::Malformed,
                             "zlib could not initialize to inflate " +
                                 std::string(what),
                             offset);
        }
        initialized_ = true;
    }
    ~InflateState() {
        if (initialized_) {
            inflateEnd(&stream_);
        }
    }
    InflateState(const InflateState&) = delete;
    InflateState& operator=(const InflateState&) = delete;

    [[nodiscard]] z_stream& stream() noexcept { return stream_; }

private:
    z_stream stream_{};
    bool initialized_ = false;
};

[[nodiscard]] std::string zlibFailureText(const z_stream& stream, int status) {
    if (stream.msg != nullptr) {
        return stream.msg;
    }
    switch (status) {
        case Z_DATA_ERROR:
            return "the deflate data is invalid or corrupt";
        case Z_NEED_DICT:
            return "the stream requires a preset dictionary";
        case Z_MEM_ERROR:
            return "zlib ran out of memory";
        case Z_STREAM_ERROR:
            return "the stream state is inconsistent";
        default:
            return "zlib error " + std::to_string(status);
    }
}

} // namespace

InflatedStream inflateZlibStream(std::span<const std::byte> payload,
                                 std::uint64_t maxBytes, std::uint64_t offset,
                                 std::string_view what) {
    const std::string scope(what);
    if (maxBytes == std::numeric_limits<std::uint64_t>::max()) {
        throw ParseError(ErrorCode::Malformed,
                         "declared size of " + scope + " overflows", offset);
    }
    // One byte of headroom: producing it proves the stream is larger than the
    // channel declares, which is rejected instead of truncating silently.
    const std::uint64_t capacity = maxBytes + 1U;
    if (capacity >
        static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        throw ParseError(ErrorCode::Malformed,
                         scope + " does not fit in the address space", offset);
    }

    InflatedStream result;
    result.bytes.resize(static_cast<std::size_t>(capacity));

    InflateState state(offset, scope);
    z_stream& stream = state.stream();
    Bytef* const input = reinterpret_cast<Bytef*>(
        const_cast<std::byte*>(payload.data()));
    const std::size_t inputSize = payload.size();
    std::size_t windowStart = 0;   ///< Input bytes handed to zlib.
    std::size_t outputStart = 0;   ///< Output bytes handed to zlib.
    std::size_t produced = 0;      ///< Decoded bytes produced.

    for (;;) {
        if (stream.avail_in == 0U && windowStart < inputSize) {
            const std::size_t window =
                std::min<std::size_t>(inputSize - windowStart, kZlibWindow);
            stream.next_in = input + windowStart;
            stream.avail_in = static_cast<uInt>(window);
            windowStart += window;
        }
        if (stream.avail_out == 0U && outputStart < result.bytes.size()) {
            const std::size_t window = std::min<std::size_t>(
                result.bytes.size() - outputStart, kZlibWindow);
            stream.next_out =
                reinterpret_cast<Bytef*>(result.bytes.data() + outputStart);
            stream.avail_out = static_cast<uInt>(window);
            outputStart += window;
        }

        const uInt availableIn = stream.avail_in;
        const uInt availableOut = stream.avail_out;
        const int status = inflate(&stream, Z_NO_FLUSH);
        produced += static_cast<std::size_t>(availableOut - stream.avail_out);
        if (produced > maxBytes) {
            throw ParseError(ErrorCode::Malformed,
                             scope + " inflates to more than the declared " +
                                 std::to_string(maxBytes) + " bytes",
                             offset);
        }
        if (status == Z_STREAM_END) {
            break;
        }
        if (status != Z_OK && status != Z_BUF_ERROR) {
            throw ParseError(ErrorCode::Malformed,
                             "cannot inflate " + scope + ": " +
                                 zlibFailureText(stream, status),
                             offset);
        }
        const bool progressed =
            stream.avail_in != availableIn || stream.avail_out != availableOut;
        if (!progressed) {
            if (stream.avail_in == 0U && windowStart == inputSize) {
                throw ParseError(
                    ErrorCode::Truncated,
                    scope + " ends before the zlib end marker (" +
                        std::to_string(produced) + " of " +
                        std::to_string(maxBytes) + " bytes inflated)",
                    offset);
            }
            throw ParseError(ErrorCode::Malformed,
                             "zlib cannot make progress inflating " + scope,
                             offset);
        }
    }

    result.consumed = windowStart - stream.avail_in;
    result.bytes.resize(produced);
    return result;
}

void reverseZipPrediction(std::span<std::byte> data, std::uint32_t width,
                          std::uint64_t rows, std::uint16_t depth,
                          std::uint64_t offset) {
    const std::uint64_t bytesPerSample =
        depth == 8U ? 1U : (depth == 16U ? 2U : (depth == 32U ? 4U : 0U));
    if (bytesPerSample == 0U) {
        throw ParseError(ErrorCode::UnsupportedFeature,
                         "ZIP prediction is not defined for " +
                             std::to_string(depth) + "-bit channels",
                         offset);
    }
    const std::uint64_t rowBytes =
        checkedMul(width, bytesPerSample, offset, "ZIP prediction row size");
    const std::uint64_t expected = checkedMul(rowBytes, rows, offset,
                                              "ZIP prediction channel size");
    if (expected != data.size()) {
        throw ParseError(ErrorCode::Malformed,
                         "ZIP prediction buffer holds " +
                             std::to_string(data.size()) + " bytes, expected " +
                             std::to_string(expected),
                         offset);
    }
    if (rowBytes == 0U || rows == 0U) {
        return;
    }
    auto* bytes = reinterpret_cast<std::uint8_t*>(data.data());
    const auto rowLength = static_cast<std::size_t>(rowBytes);
    const auto samplesPerRow = static_cast<std::size_t>(width);
    // Scratch for the 32-bit byte-plane shuffle; one row, reused.
    std::vector<std::uint8_t> interleaved(depth == 32U ? rowLength : 0U);
    for (std::uint64_t row = 0; row < rows; ++row) {
        std::uint8_t* line = bytes + static_cast<std::size_t>(row) * rowLength;
        if (depth == 8U) {
            for (std::size_t i = 1; i < rowLength; ++i) {
                line[i] = static_cast<std::uint8_t>(line[i] + line[i - 1U]);
            }
        } else if (depth == 16U) {
            for (std::size_t x = 1; x < samplesPerRow; ++x) {
                const auto previous = static_cast<std::uint16_t>(
                    (line[(x - 1U) * 2U] << 8U) | line[(x - 1U) * 2U + 1U]);
                const auto delta = static_cast<std::uint16_t>(
                    (line[x * 2U] << 8U) | line[x * 2U + 1U]);
                const auto value = static_cast<std::uint16_t>(previous + delta);
                line[x * 2U] = static_cast<std::uint8_t>(value >> 8U);
                line[x * 2U + 1U] = static_cast<std::uint8_t>(value & 0xFFU);
            }
        } else {
            // Photoshop stores each 32-bit row as four byte planes; the delta
            // runs across the whole row of planes, then the planes are
            // interleaved back into big-endian binary32 samples.
            for (std::size_t i = 1; i < rowLength; ++i) {
                line[i] = static_cast<std::uint8_t>(line[i] + line[i - 1U]);
            }
            for (std::size_t x = 0; x < samplesPerRow; ++x) {
                for (std::size_t plane = 0; plane < 4U; ++plane) {
                    interleaved[x * 4U + plane] =
                        line[plane * samplesPerRow + x];
                }
            }
            std::memcpy(line, interleaved.data(), rowLength);
        }
    }
}

std::vector<std::byte> decodeZipChannel(std::span<const std::byte> payload,
                                        std::uint32_t width,
                                        std::uint32_t height,
                                        std::uint16_t depth, bool prediction,
                                        std::uint64_t offset,
                                        bool* trailingInput) {
    if (depth == 1U) {
        throw ParseError(
            ErrorCode::UnsupportedFeature,
            "ZIP compression has no defined bit packing for a 1-bit channel",
            offset);
    }
    const std::uint64_t expected =
        decodedChannelBytes(width, height, depth, offset);
    if (expected == 0U) {
        // Group records and other zero-area channels have no samples; their
        // 2-byte channel data is only a compression code. Raw and RLE already
        // accept an empty payload here, so ZIP does too instead of demanding a
        // stream that describes zero bytes.
        if (trailingInput != nullptr) {
            *trailingInput = !payload.empty();
        }
        return {};
    }
    InflatedStream stream =
        inflateZlibStream(payload, expected, offset, "channel ZIP data");
    if (trailingInput != nullptr) {
        *trailingInput = stream.consumed < payload.size();
    }
    if (stream.bytes.size() != expected) {
        throw ParseError(ErrorCode::Truncated,
                         "channel ZIP data inflated to " +
                             std::to_string(stream.bytes.size()) +
                             " bytes, expected " + std::to_string(expected),
                         offset);
    }
    if (prediction) {
        reverseZipPrediction(std::span<std::byte>(stream.bytes), width,
                             height, depth, offset);
    }
    return std::move(stream.bytes);
}

std::vector<std::byte> decodeZipComposite(
    std::span<const std::byte> payload, std::uint32_t width,
    std::uint32_t height, std::uint16_t depth, std::uint32_t channelCount,
    bool prediction, std::uint64_t offset, std::size_t* consumed) {
    if (consumed != nullptr) {
        *consumed = 0;
    }
    if (channelCount == 0U) {
        return {};
    }
    if (depth == 1U) {
        throw ParseError(
            ErrorCode::UnsupportedFeature,
            "ZIP compression has no defined bit packing for a 1-bit composite",
            offset);
    }
    const std::uint64_t planeBytes =
        decodedChannelBytes(width, height, depth, offset);
    if (planeBytes == 0U) {
        return {};
    }
    const std::uint64_t total = checkedMul(planeBytes, channelCount, offset,
                                           "merged composite size");

    std::vector<std::byte> output;
    std::size_t position = 0;
    std::uint64_t decoded = 0;
    std::uint64_t streamIndex = 0;
    while (decoded < total) {
        // The first stream may cover the whole composite or a single plane.
        // Inflating it with the larger cap distinguishes the two framings;
        // a stream never produces more than its cap.
        const std::uint64_t cap = decoded == 0U ? total : planeBytes;
        const std::string scope = "merged composite ZIP stream " +
                                  std::to_string(streamIndex);
        InflatedStream stream = inflateZlibStream(
            payload.subspan(position), cap, offset, scope);
        if (decoded == 0U && stream.bytes.size() == total) {
            // One stream for every plane (psd-tools writes this framing).
            position += stream.consumed;
            output = std::move(stream.bytes);
            decoded = total;
            break;
        }
        if (stream.bytes.size() != planeBytes) {
            throw ParseError(ErrorCode::Malformed,
                             scope + " inflated to " +
                                 std::to_string(stream.bytes.size()) +
                                 " bytes, expected " +
                                 std::to_string(planeBytes) +
                                 " bytes for one plane or " +
                                 std::to_string(total) +
                                 " bytes for all planes",
                             offset);
        }
        if (stream.consumed == 0U) {
            throw ParseError(ErrorCode::Malformed,
                             scope + " consumed no compressed data", offset);
        }
        position += stream.consumed;
        output.insert(output.end(), stream.bytes.begin(), stream.bytes.end());
        decoded += planeBytes;
        ++streamIndex;
    }

    if (consumed != nullptr) {
        *consumed = position;
    }
    if (prediction) {
        // Each plane starts on a row boundary, so applying the filter to
        // height * channelCount rows is the same for either framing.
        const std::uint64_t rows =
            static_cast<std::uint64_t>(height) * channelCount;
        reverseZipPrediction(std::span<std::byte>(output), width, rows,
                             depth, offset);
    }
    return output;
}

std::vector<std::byte> encodeZlibStream(std::span<const std::byte> payload,
                                       std::uint64_t offset,
                                       std::string_view what) {
    const std::string scope(what);
    z_stream stream{};
    if (deflateInit(&stream, Z_DEFAULT_COMPRESSION) != Z_OK) {
        throw ParseError(ErrorCode::Malformed,
                         "zlib could not initialize to deflate " + scope,
                         offset);
    }
    struct Guard {
        z_stream* state;
        ~Guard() { deflateEnd(state); }
    } guard{&stream};

    std::vector<std::byte> output;
    std::array<std::byte, 64U * 1024U> chunk{};
    std::size_t inputPosition = 0;
    for (;;) {
        if (stream.avail_in == 0U && inputPosition < payload.size()) {
            const std::size_t window = std::min<std::size_t>(
                payload.size() - inputPosition, kZlibWindow);
            stream.next_in = reinterpret_cast<Bytef*>(
                const_cast<std::byte*>(payload.data() + inputPosition));
            stream.avail_in = static_cast<uInt>(window);
            inputPosition += window;
        }
        stream.next_out = reinterpret_cast<Bytef*>(chunk.data());
        stream.avail_out = static_cast<uInt>(chunk.size());
        const int flush = inputPosition == payload.size() ? Z_FINISH
                                                          : Z_NO_FLUSH;
        const int status = deflate(&stream, flush);
        const std::size_t produced = chunk.size() - stream.avail_out;
        output.insert(output.end(), chunk.begin(),
                      chunk.begin() + static_cast<std::ptrdiff_t>(produced));
        if (status == Z_STREAM_END) {
            break;
        }
        if (status != Z_OK) {
            throw ParseError(ErrorCode::Malformed,
                             "cannot deflate " + scope + ": " +
                                 zlibFailureText(stream, status),
                             offset);
        }
        if (flush == Z_FINISH && produced == 0U) {
            throw ParseError(ErrorCode::Malformed,
                             "zlib cannot finish deflating " + scope,
                             offset);
        }
    }
    return output;
}

void applyZipPrediction(std::span<std::byte> data, std::uint32_t width,
                        std::uint64_t rows, std::uint16_t depth,
                        std::uint64_t offset) {
    const std::uint64_t bytesPerSample =
        depth == 8U ? 1U : (depth == 16U ? 2U : (depth == 32U ? 4U : 0U));
    if (bytesPerSample == 0U) {
        throw ParseError(ErrorCode::UnsupportedFeature,
                         "ZIP prediction is not defined for " +
                             std::to_string(depth) + "-bit channels",
                         offset);
    }
    const std::uint64_t rowBytes =
        checkedMul(width, bytesPerSample, offset, "ZIP prediction row size");
    const std::uint64_t expected =
        checkedMul(rowBytes, rows, offset, "ZIP prediction channel size");
    if (expected != data.size()) {
        throw ParseError(ErrorCode::Malformed,
                         "ZIP prediction buffer holds " +
                             std::to_string(data.size()) + " bytes, expected " +
                             std::to_string(expected),
                         offset);
    }
    if (rowBytes == 0U || rows == 0U) {
        return;
    }
    auto* bytes = reinterpret_cast<std::uint8_t*>(data.data());
    const auto rowLength = static_cast<std::size_t>(rowBytes);
    const auto samplesPerRow = static_cast<std::size_t>(width);
    std::vector<std::uint8_t> planes(depth == 32U ? rowLength : 0U);
    for (std::uint64_t row = 0; row < rows; ++row) {
        std::uint8_t* line = bytes + static_cast<std::size_t>(row) * rowLength;
        if (depth == 8U) {
            for (std::size_t i = rowLength; i-- > 1U;) {
                line[i] = static_cast<std::uint8_t>(line[i] - line[i - 1U]);
            }
        } else if (depth == 16U) {
            for (std::size_t x = samplesPerRow; x-- > 1U;) {
                const auto previous = static_cast<std::uint16_t>(
                    (line[(x - 1U) * 2U] << 8U) | line[(x - 1U) * 2U + 1U]);
                const auto value = static_cast<std::uint16_t>(
                    (line[x * 2U] << 8U) | line[x * 2U + 1U]);
                const auto delta = static_cast<std::uint16_t>(value - previous);
                line[x * 2U] = static_cast<std::uint8_t>(delta >> 8U);
                line[x * 2U + 1U] =
                    static_cast<std::uint8_t>(delta & 0xFFU);
            }
        } else {
            // De-interleave the row into four byte planes, delta the whole
            // row of planes, and store that; reverseZipPrediction undoes it.
            for (std::size_t x = 0; x < samplesPerRow; ++x) {
                for (std::size_t plane = 0; plane < 4U; ++plane) {
                    planes[plane * samplesPerRow + x] =
                        line[x * 4U + plane];
                }
            }
            for (std::size_t i = rowLength; i-- > 1U;) {
                planes[i] = static_cast<std::uint8_t>(planes[i] -
                                                      planes[i - 1U]);
            }
            std::memcpy(line, planes.data(), rowLength);
        }
    }
}

std::vector<std::byte> encodeZipChannel(std::span<const std::byte> samples,
                                        std::uint32_t width,
                                        std::uint32_t height,
                                        std::uint16_t depth, bool prediction,
                                        std::uint64_t offset) {
    if (depth == 1U) {
        throw ParseError(
            ErrorCode::UnsupportedFeature,
            "ZIP compression has no defined bit packing for a 1-bit channel",
            offset);
    }
    const std::uint64_t expected =
        decodedChannelBytes(width, height, depth, offset);
    if (static_cast<std::uint64_t>(samples.size()) != expected) {
        throw ParseError(ErrorCode::Malformed,
                         "channel sample data holds " +
                             std::to_string(samples.size()) + " bytes, expected " +
                             std::to_string(expected),
                         offset);
    }
    std::vector<std::byte> stored(samples.begin(), samples.end());
    if (prediction) {
        applyZipPrediction(std::span<std::byte>(stored), width, height,
                           depth, offset);
    }
    return encodeZlibStream(stored, offset, "channel ZIP data");
}

} // namespace psd::detail
