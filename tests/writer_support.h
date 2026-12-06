// SPDX-License-Identifier: BSD-2-Clause
//
// Shared helpers for the writer tests: build a model in memory, serialize it,
// read it back, and compare the samples the reader exposes. The write/read
// round-trip is the contract under test, so a failure to write or re-read is a
// fatal precondition, not a result the case can assert on.
#pragma once

#include "fixture_util.h"
#include "psd/psd.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <streambuf>
#include <string>
#include <utility>
#include <vector>

namespace psdtest {

using Bytes = std::vector<std::byte>;

/// A compression a case can ask the writer for when the test is about
/// something else (32-bit layer records, a Lab float document). ZIP with
/// prediction is the narrowest codec, so it flushes out a bad sample path. A
/// PSD_CORE_ENABLE_ZIP=OFF build has no deflate and the writer refuses
/// compression 2 and 3 (writer_refuses_zip_channels_without_zlib), so such a
/// build uses RLE instead of losing the case.
inline constexpr std::uint16_t kLosslessWriteCompression =
#if PSD_CORE_HAS_ZIP
    3;
#else
    1;
#endif

[[nodiscard]] inline Bytes bytesOf(std::initializer_list<int> values) {
    Bytes result;
    result.reserve(values.size());
    for (const int value : values) {
        result.push_back(static_cast<std::byte>(value & 0xFF));
    }
    return result;
}

[[nodiscard]] inline Bytes repeated(std::size_t count, int value) {
    return Bytes(count, static_cast<std::byte>(value & 0xFF));
}

[[nodiscard]] inline Bytes be16(std::initializer_list<int> values) {
    Bytes result;
    result.reserve(values.size() * 2U);
    for (const int value : values) {
        result.push_back(static_cast<std::byte>((value >> 8) & 0xFF));
        result.push_back(static_cast<std::byte>(value & 0xFF));
    }
    return result;
}

[[nodiscard]] inline Bytes beFloat(std::initializer_list<float> values) {
    Bytes result;
    result.reserve(values.size() * 4U);
    for (const float value : values) {
        const std::uint32_t bits = std::bit_cast<std::uint32_t>(value);
        result.push_back(static_cast<std::byte>((bits >> 24U) & 0xFFU));
        result.push_back(static_cast<std::byte>((bits >> 16U) & 0xFFU));
        result.push_back(static_cast<std::byte>((bits >> 8U) & 0xFFU));
        result.push_back(static_cast<std::byte>(bits & 0xFFU));
    }
    return result;
}

[[nodiscard]] inline std::shared_ptr<psd::ChannelData>
makeData(std::uint32_t width, std::uint32_t height, std::uint16_t depth,
         Bytes bytes) {
    auto data = std::make_shared<psd::ChannelData>();
    data->width = width;
    data->height = height;
    data->depth = depth;
    data->bytes = std::move(bytes);
    return data;
}

[[nodiscard]] inline psd::Channel makeChannel(std::int16_t id,
                                              std::uint32_t width,
                                              std::uint32_t height,
                                              std::uint16_t depth, Bytes bytes,
                                              std::uint16_t compression = 0) {
    psd::Channel channel;
    channel.id = id;
    channel.compression = compression;
    channel.depth = depth;
    channel.data = makeData(width, height, depth, std::move(bytes));
    return channel;
}

[[nodiscard]] inline std::shared_ptr<psd::ImageData>
makeComposite(const psd::Header& header, std::uint16_t compression,
              const std::vector<std::int16_t>& ids,
              const std::vector<Bytes>& planes) {
    auto image = std::make_shared<psd::ImageData>();
    image->compression = compression;
    for (std::size_t index = 0; index < ids.size(); ++index) {
        image->channels.push_back(makeChannel(ids[index], header.width,
                                              header.height, header.depth,
                                              planes[index], compression));
    }
    return image;
}

[[nodiscard]] inline std::shared_ptr<psd::ImageData>
mutableComposite(const psd::Document& document) {
    return std::make_shared<psd::ImageData>(*document.composite);
}

inline void replaceBytes(psd::Channel& channel, Bytes bytes) {
    auto data = std::make_shared<psd::ChannelData>(*channel.data);
    data->bytes = std::move(bytes);
    channel.data = data;
}

inline void replaceDimensions(psd::Channel& channel, std::uint32_t width,
                              std::uint32_t height) {
    auto data = std::make_shared<psd::ChannelData>(*channel.data);
    data->width = width;
    data->height = height;
    channel.data = data;
}

// ------------------------------------------------------------------ writing

struct WriteOutcome {
    bool ok = false;
    psd::ErrorCode code = psd::ErrorCode::None;
    std::string message;
    std::string bytes;
};

[[nodiscard]] inline WriteOutcome runWrite(const psd::Document& document,
                                           const psd::WriteOptions& options,
                                           psd::Diagnostics* diagnostics =
                                               nullptr) {
    std::ostringstream output;
    const auto result = psd::write(document, options, output, diagnostics);
    WriteOutcome outcome;
    outcome.ok = result.ok();
    if (!result.ok()) {
        outcome.code = result.status().code;
        outcome.message = result.status().message;
    }
    outcome.bytes = output.str();
    return outcome;
}

/// Read serialized bytes and abort the case when the reader rejects them.
[[nodiscard]] inline psd::Document readBytes(const std::string& bytes,
                                             const psd::ReadOptions& options =
                                                 {}) {
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    auto result = psd::read(span, options);
    if (!result.ok()) {
        FAIL(std::string("read(serialized) failed: ") +
             psd::errorCodeName(result.status().code) + ": " +
             result.status().message);
    }
    return std::move(result).value();
}

/// Serialize a document and read the bytes back. `encoded` receives the bytes
/// when the test asserts on the serialized form itself.
[[nodiscard]] inline psd::Document writeThenRead(
    const psd::Document& document, const psd::WriteOptions& options,
    std::string* encoded = nullptr, psd::Diagnostics* diagnostics = nullptr) {
    const WriteOutcome outcome = runWrite(document, options, diagnostics);
    if (!outcome.ok) {
        FAIL("write failed: " + std::string(psd::errorCodeName(outcome.code)) +
             ": " + outcome.message);
    }
    if (encoded != nullptr) {
        *encoded = outcome.bytes;
    }
    return readBytes(outcome.bytes);
}

// ------------------------------------------------------------------ lookups

[[nodiscard]] inline const psd::Channel*
findChannel(const std::vector<psd::Channel>& channels, std::int16_t id) {
    for (const auto& channel : channels) {
        if (channel.id == id) {
            return &channel;
        }
    }
    return nullptr;
}

[[nodiscard]] inline const psd::Channel* findComposite(
    const psd::Document& document, std::int16_t id) {
    return document.composite != nullptr ? document.composite->find(id)
                                         : nullptr;
}

[[nodiscard]] inline const psd::AdditionalInfo*
findTag(const std::vector<psd::AdditionalInfo>& tags, const char* key) {
    for (const auto& tag : tags) {
        if (psd::fourccToString(tag.key) == key) {
            return &tag;
        }
    }
    return nullptr;
}

/// A stream buffer that accepts nothing, for the write error path.
class FailingBuffer final : public std::streambuf {
protected:
    std::streamsize xsputn(const char*, std::streamsize) override {
        return 0;
    }
    int_type overflow(int_type) override { return traits_type::eof(); }
};

} // namespace psdtest

/// Assert that a write fails with `expected`, an empty output stream, and a
/// message. A macro rather than a function so the failure points at the case.
#define EXPECT_WRITE_FAILURE(document, options, expected)                      \
    do {                                                                       \
        const ::psdtest::WriteOutcome outcome__ =                              \
            ::psdtest::runWrite((document), (options));                        \
        INFO("expected " << ::psd::errorCodeName(expected) << " from write");  \
        CHECK(!outcome__.ok);                                                  \
        CHECK(static_cast<int>(expected) ==                                    \
              static_cast<int>(outcome__.code));                               \
        CHECK(!outcome__.message.empty());                                     \
        CHECK(outcome__.bytes.size() == 0U);                                   \
    } while (false)
