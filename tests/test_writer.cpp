// SPDX-License-Identifier: BSD-2-Clause
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <streambuf>
#include <string>
#include <utility>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;

[[nodiscard]] Bytes bytesOf(std::initializer_list<int> values) {
    Bytes result;
    result.reserve(values.size());
    for (const int value : values) {
        result.push_back(static_cast<std::byte>(value & 0xFF));
    }
    return result;
}

[[nodiscard]] Bytes repeated(std::size_t count, int value) {
    return Bytes(count, static_cast<std::byte>(value & 0xFF));
}

[[nodiscard]] Bytes be16(std::initializer_list<int> values) {
    Bytes result;
    result.reserve(values.size() * 2U);
    for (const int value : values) {
        result.push_back(static_cast<std::byte>((value >> 8) & 0xFF));
        result.push_back(static_cast<std::byte>(value & 0xFF));
    }
    return result;
}

[[nodiscard]] std::shared_ptr<psd::ChannelData>
makeData(std::uint32_t width, std::uint32_t height, std::uint16_t depth,
         Bytes bytes) {
    auto data = std::make_shared<psd::ChannelData>();
    data->width = width;
    data->height = height;
    data->depth = depth;
    data->bytes = std::move(bytes);
    return data;
}

[[nodiscard]] psd::Channel makeChannel(std::int16_t id, std::uint32_t width,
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

void replaceBytes(psd::Channel& channel, Bytes bytes) {
    auto data = std::make_shared<psd::ChannelData>(*channel.data);
    data->bytes = std::move(bytes);
    channel.data = data;
}

void replaceDimensions(psd::Channel& channel, std::uint32_t width,
                       std::uint32_t height) {
    auto data = std::make_shared<psd::ChannelData>(*channel.data);
    data->width = width;
    data->height = height;
    channel.data = data;
}

[[nodiscard]] std::shared_ptr<psd::ImageData>
mutableComposite(const psd::Document& document) {
    return std::make_shared<psd::ImageData>(*document.composite);
}

[[nodiscard]] std::shared_ptr<psd::ImageData>
makeComposite(psd::Header header, std::uint16_t compression,
              const std::vector<std::int16_t>& ids,
              const std::vector<Bytes>& planes) {
    auto image = std::make_shared<psd::ImageData>();
    image->compression = compression;
    for (std::size_t index = 0; index < ids.size(); ++index) {
        image->channels.push_back(makeChannel(
            ids[index], header.width, header.height, header.depth,
            planes[index], compression));
    }
    return image;
}

[[nodiscard]] psd::Document grayDocument(std::uint32_t width,
                                         std::uint32_t height,
                                         std::uint16_t depth) {
    psd::Document document;
    document.header.version = 1;
    document.header.channels = 1;
    document.header.width = width;
    document.header.height = height;
    document.header.depth = depth;
    document.header.colorMode =
        static_cast<std::uint16_t>(psd::ColorMode::Grayscale);
    return document;
}

struct WriteOutcome {
    bool ok = false;
    psd::ErrorCode code = psd::ErrorCode::None;
    std::string message;
    std::string bytes;
};

[[nodiscard]] WriteOutcome runWrite(const psd::Document& document,
                                    const psd::WriteOptions& options,
                                    psd::Diagnostics* diagnostics = nullptr) {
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

[[nodiscard]] std::optional<psd::Document>
readBytes(psdtest::Context& ctx, const std::string& bytes,
          const psd::ReadOptions& options = {}) {
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    auto result = psd::read(span, options);
    if (!result.ok()) {
        ctx.fail(std::string("read(serialized) failed: ") +
                     psd::errorCodeName(result.status().code) + ": " +
                     result.status().message,
                 __FILE__, __LINE__);
        return std::nullopt;
    }
    return std::move(result).value();
}

[[nodiscard]] std::optional<psd::Document>
writeThenRead(psdtest::Context& ctx, const psd::Document& document,
              const psd::WriteOptions& options, std::string* encoded = nullptr,
              psd::Diagnostics* diagnostics = nullptr) {
    const WriteOutcome outcome = runWrite(document, options, diagnostics);
    if (!outcome.ok) {
        ctx.fail(std::string("write failed: ") +
                     psd::errorCodeName(outcome.code) + ": " +
                     outcome.message,
                 __FILE__, __LINE__);
        return std::nullopt;
    }
    if (encoded != nullptr) {
        *encoded = outcome.bytes;
    }
    return readBytes(ctx, outcome.bytes);
}

void expectWriteFailure(psdtest::Context& ctx, const psd::Document& document,
                        const psd::WriteOptions& options,
                        psd::ErrorCode expected) {
    const WriteOutcome outcome = runWrite(document, options);
    CHECK(ctx, !outcome.ok);
    CHECK_EQ(ctx, static_cast<int>(expected),
             static_cast<int>(outcome.code));
    CHECK(ctx, !outcome.message.empty());
    CHECK_EQ(ctx, outcome.bytes.size(), 0U);
}

void checkBytes(psdtest::Context& ctx, const std::vector<std::byte>& actual,
                const std::vector<std::byte>& expected, const char* label) {
    CHECK_EQ(ctx, actual.size(), expected.size());
    if (actual.size() != expected.size()) {
        return;
    }
    for (std::size_t index = 0; index < actual.size(); ++index) {
        if (actual[index] != expected[index]) {
            ctx.fail(std::string(label) + " differs at byte " +
                         std::to_string(index),
                     __FILE__, __LINE__);
            return;
        }
    }
}

[[nodiscard]] const psd::Channel* findChannel(const std::vector<psd::Channel>& channels,
                                              std::int16_t id) {
    for (const auto& channel : channels) {
        if (channel.id == id) {
            return &channel;
        }
    }
    return nullptr;
}

[[nodiscard]] const psd::AdditionalInfo*
findTag(const std::vector<psd::AdditionalInfo>& tags, const char* key) {
    for (const auto& tag : tags) {
        if (psd::fourccToString(tag.key) == key) {
            return &tag;
        }
    }
    return nullptr;
}

class FailingBuffer final : public std::streambuf {
protected:
    std::streamsize xsputn(const char*, std::streamsize) override {
        return 0;
    }
    int_type overflow(int_type) override { return traits_type::eof(); }
};

} // namespace

PSD_TEST(writer_grayscale_8bit_raw) {
    psd::Document document = grayDocument(3, 2, 8);

    psd::Layer layer;
    layer.psdId = 42;
    layer.name = "Gray base";
    layer.unicodeName = "Gray base";
    layer.rect = psd::Rect{0, 0, 2, 3};
    layer.kind = psd::LayerKind::Pixel;
    layer.blendMode = {'m', 'u', 'l', ' '};
    layer.opacity = 200;
    layer.fillOpacity = 128;
    layer.clipping = 1;
    layer.flags = 0x02;
    layer.channels.push_back(
        makeChannel(0, 3, 2, 8, bytesOf({1, 2, 3, 4, 5, 6})));
    psd::Mask mask;
    mask.rect = psd::Rect{0, 0, 2, 2};
    mask.defaultColor = 0;
    mask.flags = 0x05;
    layer.mask = mask;
    layer.channels.push_back(makeChannel(-2, 2, 2, 8, bytesOf({10, 20, 30, 40})));
    psd::AdditionalInfo custom;
    custom.key = {'a', 'b', 'c', 'd'};
    custom.data = bytesOf({0x11, 0x22, 0x33});
    layer.additionalInfo.push_back(custom);
    document.layers.push_back(layer);

    document.composite = makeComposite(
        document.header, 0, {0}, {bytesOf({7, 8, 9, 10, 11, 12})});

    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    const auto& doc = *readBack;
    CHECK_EQ(ctx, doc.header.depth, 8);
    CHECK_EQ(ctx, doc.header.width, 3U);
    CHECK_EQ(ctx, doc.header.height, 2U);
    CHECK_EQ(ctx, doc.header.colorMode,
             static_cast<std::uint16_t>(psd::ColorMode::Grayscale));
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto& resultLayer = doc.layers[0];
    CHECK_EQ(ctx, resultLayer.psdId, 42);
    CHECK_EQ(ctx, resultLayer.name, std::string("Gray base"));
    CHECK_EQ(ctx, resultLayer.unicodeName, std::string("Gray base"));
    CHECK_EQ(ctx, resultLayer.rect.top, 0);
    CHECK_EQ(ctx, resultLayer.rect.bottom, 2);
    CHECK_EQ(ctx, resultLayer.rect.right, 3);
    CHECK_EQ(ctx, resultLayer.opacity, 200);
    CHECK_EQ(ctx, resultLayer.fillOpacity, 128);
    CHECK_EQ(ctx, resultLayer.clipping, 1);
    CHECK(ctx, !resultLayer.visible());
    CHECK_EQ(ctx, psd::fourccToString(resultLayer.blendMode),
             std::string("mul "));
    REQUIRE(ctx, resultLayer.mask.has_value());
    CHECK_EQ(ctx, resultLayer.mask->flags, 0x05);
    CHECK(ctx, resultLayer.mask->inverted());
    CHECK(ctx, resultLayer.mask->positionRelativeToLayer());
    const auto* gray = findChannel(resultLayer.channels, 0);
    const auto* maskChannel = findChannel(resultLayer.channels, -2);
    REQUIRE(ctx, gray != nullptr && gray->decoded());
    REQUIRE(ctx, maskChannel != nullptr && maskChannel->decoded());
    checkBytes(ctx, gray->data->bytes, bytesOf({1, 2, 3, 4, 5, 6}), "gray");
    checkBytes(ctx, maskChannel->data->bytes,
               bytesOf({10, 20, 30, 40}), "mask");
    const auto* customTag = findTag(resultLayer.additionalInfo, "abcd");
    REQUIRE(ctx, customTag != nullptr);
    checkBytes(ctx, customTag->data, bytesOf({0x11, 0x22, 0x33}), "tag");
    REQUIRE(ctx, doc.composite != nullptr);
    REQUIRE(ctx, doc.composite->channels.size() == 1U);
    checkBytes(ctx, doc.composite->channels[0].data->bytes,
               bytesOf({7, 8, 9, 10, 11, 12}), "composite");
}

PSD_TEST(writer_rgb8_psb_rle_nested_group) {
    psd::Document document;
    document.header.version = 1;
    document.header.channels = 4;
    document.header.width = 5;
    document.header.height = 4;
    document.header.depth = 8;
    document.header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::RGB);

    psd::Layer outer;
    outer.serializedIndex = 0;
    outer.psdId = 1;
    outer.name = "Outer";
    outer.unicodeName = "Outer";
    outer.kind = psd::LayerKind::Group;
    outer.divider = psd::SectionDivider::ClosedFolder;
    outer.blendMode = {'s', 'c', 'r', 'n'};
    outer.opacity = 180;
    outer.fillOpacity = 77;

    psd::Layer inner;
    inner.psdId = 2;
    inner.name = "Inner";
    inner.unicodeName = "Inner";
    inner.rect = psd::Rect{1, 1, 3, 4};
    inner.kind = psd::LayerKind::Pixel;
    inner.channels.push_back(
        makeChannel(0, 3, 2, 8, bytesOf({1, 2, 3, 4, 5, 6}), 1));
    inner.channels.push_back(
        makeChannel(1, 3, 2, 8, bytesOf({7, 8, 9, 10, 11, 12}), 1));
    inner.channels.push_back(
        makeChannel(2, 3, 2, 8, bytesOf({13, 14, 15, 16, 17, 18}), 1));
    inner.channels.push_back(
        makeChannel(-1, 3, 2, 8, bytesOf({200, 201, 202, 203, 204, 205}), 1));
    outer.children.push_back(inner);

    psd::Layer top;
    top.psdId = 3;
    top.name = "Top";
    top.unicodeName = "Top";
    top.rect = psd::Rect{0, 0, 4, 5};
    top.kind = psd::LayerKind::Pixel;
    for (std::int16_t id = 0; id < 3; ++id) {
        top.channels.push_back(makeChannel(
            id, 5, 4, 8, repeated(20, 30 + id), 1));
    }
    top.channels.push_back(makeChannel(-1, 5, 4, 8, repeated(20, 240), 1));

    document.layers.push_back(outer);
    document.layers.push_back(top);
    document.composite = makeComposite(
        document.header, 1, {0, 1, 2, -1},
        {repeated(20, 1), repeated(20, 2), repeated(20, 3),
         repeated(20, 200)});

    psd::WriteOptions options;
    options.version = 2;
    options.depth = 0;
    std::string encoded;
    const auto readBack = writeThenRead(ctx, document, options, &encoded);
    REQUIRE(ctx, readBack.has_value());
    CHECK_EQ(ctx, encoded.size() > 4U, true);
    CHECK_EQ(ctx, encoded.compare(0, 4, "8BPS"), 0);
    CHECK_EQ(ctx, static_cast<unsigned char>(encoded[4]), 0U);
    CHECK_EQ(ctx, static_cast<unsigned char>(encoded[5]), 2U);

    const auto& doc = *readBack;
    CHECK_EQ(ctx, doc.header.version, 2);
    CHECK(ctx, doc.header.isPsb());
    CHECK_EQ(ctx, doc.header.depth, 8);
    CHECK_EQ(ctx, doc.header.channels, 4);
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    REQUIRE(ctx, doc.layers.size() == 2U);
    const auto& resultOuter = doc.layers[0];
    CHECK(ctx, resultOuter.isGroup());
    CHECK_EQ(ctx, resultOuter.psdId, 1);
    CHECK_EQ(ctx, resultOuter.name, std::string("Outer"));
    CHECK(ctx, resultOuter.divider == psd::SectionDivider::ClosedFolder);
    CHECK_EQ(ctx, resultOuter.opacity, 180);
    CHECK_EQ(ctx, resultOuter.fillOpacity, 77);
    CHECK_EQ(ctx, psd::fourccToString(resultOuter.blendMode),
             std::string("scrn"));
    REQUIRE(ctx, resultOuter.groupSection.has_value());
    REQUIRE(ctx, resultOuter.children.size() == 1U);
    const auto& resultInner = resultOuter.children[0];
    CHECK_EQ(ctx, resultInner.psdId, 2);
    CHECK_EQ(ctx, resultInner.rect.top, 1);
    CHECK_EQ(ctx, resultInner.rect.left, 1);
    CHECK_EQ(ctx, resultInner.rect.bottom, 3);
    CHECK_EQ(ctx, resultInner.rect.right, 4);
    REQUIRE(ctx, resultInner.channels.size() == 4U);
    for (const auto& channel : resultInner.channels) {
        CHECK_EQ(ctx, channel.compression, 1);
        REQUIRE(ctx, channel.decoded());
    }
    const auto* innerRed = findChannel(resultInner.channels, 0);
    REQUIRE(ctx, innerRed != nullptr && innerRed->decoded());
    checkBytes(ctx, innerRed->data->bytes, bytesOf({1, 2, 3, 4, 5, 6}),
               "inner red");
    const auto& resultTop = doc.layers[1];
    CHECK_EQ(ctx, resultTop.psdId, 3);
    CHECK_EQ(ctx, resultTop.rect.bottom, 4);
    CHECK_EQ(ctx, resultTop.rect.right, 5);
    const auto* topAlpha = findChannel(resultTop.channels, -1);
    REQUIRE(ctx, topAlpha != nullptr && topAlpha->decoded());
    checkBytes(ctx, topAlpha->data->bytes, repeated(20, 240), "top alpha");
    REQUIRE(ctx, doc.composite != nullptr);
    CHECK_EQ(ctx, doc.composite->compression, 1);
    REQUIRE(ctx, doc.composite->channels.size() == 4U);
    checkBytes(ctx, doc.composite->channels[3].data->bytes, repeated(20, 200),
               "composite alpha");
}

PSD_TEST(writer_16bit_raw_and_rle) {
    psd::Document document = grayDocument(2, 2, 16);
    psd::Layer layer;
    layer.psdId = 7;
    layer.name = "Deep";
    layer.unicodeName = "Deep";
    layer.rect = psd::Rect{0, 0, 2, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(
        makeChannel(0, 2, 2, 16, be16({0x0102, 0x0304, 0x0506, 0x0708})));
    document.layers.push_back(layer);
    document.composite = makeComposite(
        document.header, 0, {0},
        {be16({0x1111, 0x2222, 0x3333, 0x4444})});

    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    std::string encodedRaw;
    const auto readRaw = writeThenRead(ctx, document, options, &encodedRaw);
    REQUIRE(ctx, readRaw.has_value());
    CHECK_EQ(ctx, readRaw->header.depth, 16);
    CHECK_EQ(ctx, readRaw->diagnostics.size(), 0U);
    REQUIRE(ctx, readRaw->layers.size() == 1U);
    const auto* gray = findChannel(readRaw->layers[0].channels, 0);
    REQUIRE(ctx, gray != nullptr && gray->decoded());
    CHECK_EQ(ctx, gray->data->sample16(0, 0), 0x0102);
    CHECK_EQ(ctx, gray->data->sample16(1, 1), 0x0708);
    checkBytes(ctx, readRaw->composite->channels[0].data->bytes,
               be16({0x1111, 0x2222, 0x3333, 0x4444}), "composite16");
    CHECK(ctx, encodedRaw.find("Lr16") != std::string::npos);

    document.layers[0].channels[0].compression = 1;
    auto rleComposite = mutableComposite(document);
    rleComposite->compression = 1;
    rleComposite->channels[0].compression = 1;
    document.composite = rleComposite;
    std::string encodedRle;
    const auto readRle = writeThenRead(ctx, document, options, &encodedRle);
    REQUIRE(ctx, readRle.has_value());
    REQUIRE(ctx, readRle->layers.size() == 1U);
    const auto* rleGray = findChannel(readRle->layers[0].channels, 0);
    REQUIRE(ctx, rleGray != nullptr && rleGray->decoded());
    CHECK_EQ(ctx, rleGray->compression, 1);
    checkBytes(ctx, rleGray->data->bytes,
               be16({0x0102, 0x0304, 0x0506, 0x0708}), "rle gray16");
    CHECK_EQ(ctx, readRle->composite->compression, 1);
    checkBytes(ctx, readRle->composite->channels[0].data->bytes,
               be16({0x1111, 0x2222, 0x3333, 0x4444}), "rle composite16");
}

PSD_TEST(writer_16bit_psb_roundtrip) {
    psd::Document document = grayDocument(2, 2, 16);
    psd::Layer layer;
    layer.psdId = 8;
    layer.name = "PSB Deep";
    layer.unicodeName = "PSB Deep";
    layer.rect = psd::Rect{0, 0, 2, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(
        makeChannel(0, 2, 2, 16, be16({1, 2, 3, 4}), 1));
    document.layers.push_back(layer);
    document.composite = makeComposite(document.header, 1, {0},
                                       {be16({9, 8, 7, 6})});

    psd::WriteOptions options;
    options.version = 2;
    options.depth = 16;
    std::string encoded;
    const auto readBack = writeThenRead(ctx, document, options, &encoded);
    REQUIRE(ctx, readBack.has_value());
    CHECK_EQ(ctx, readBack->header.version, 2);
    CHECK_EQ(ctx, readBack->header.depth, 16);
    CHECK(ctx, encoded.find("Lr16") != std::string::npos);
    REQUIRE(ctx, readBack->layers.size() == 1U);
    const auto* gray = findChannel(readBack->layers[0].channels, 0);
    REQUIRE(ctx, gray != nullptr && gray->decoded());
    checkBytes(ctx, gray->data->bytes, be16({1, 2, 3, 4}), "psb gray16");
}

PSD_TEST(writer_zero_layers_composite_only) {
    psd::Document document = grayDocument(1, 1, 8);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({0x7F})});

    psd::WriteOptions options;
    options.version = 1;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    CHECK_EQ(ctx, readBack->layers.size(), 0U);
    CHECK_EQ(ctx, readBack->diagnostics.size(), 0U);
    REQUIRE(ctx, readBack->composite != nullptr);
    CHECK_EQ(ctx, readBack->composite->channels[0].data->sample8(0, 0), 0x7F);

    options.version = 2;
    const auto readPsb = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readPsb.has_value());
    CHECK_EQ(ctx, readPsb->header.version, 2);
    CHECK_EQ(ctx, readPsb->layers.size(), 0U);
    REQUIRE(ctx, readPsb->composite != nullptr);
    CHECK_EQ(ctx, readPsb->composite->channels[0].data->sample8(0, 0), 0x7F);
}

PSD_TEST(writer_group_without_bounding_record) {
    psd::Document document;
    document.header.channels = 3;
    document.header.width = 2;
    document.header.height = 2;
    document.header.depth = 8;
    document.header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::RGB);

    psd::Layer group;
    group.psdId = 50;
    group.name = "手動";
    group.unicodeName = "手動";
    group.kind = psd::LayerKind::Group;
    // No divider and no groupSection: the writer must synthesize both the
    // opening bounding record and an open closing record.
    psd::Layer child;
    child.psdId = 51;
    child.name = "Child";
    child.unicodeName = "Child";
    child.rect = psd::Rect{0, 0, 2, 2};
    child.kind = psd::LayerKind::Pixel;
    for (std::int16_t id = 0; id < 3; ++id) {
        child.channels.push_back(
            makeChannel(id, 2, 2, 8, repeated(4, 10 + id)));
    }
    group.children.push_back(child);
    document.layers.push_back(group);
    document.composite = makeComposite(
        document.header, 0, {0, 1, 2},
        {repeated(4, 1), repeated(4, 2), repeated(4, 3)});

    psd::WriteOptions options;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    REQUIRE(ctx, readBack->layers.size() == 1U);
    const auto& resultGroup = readBack->layers[0];
    CHECK(ctx, resultGroup.isGroup());
    CHECK_EQ(ctx, resultGroup.psdId, 50);
    CHECK_EQ(ctx, resultGroup.displayName(), std::string("手動"));
    CHECK(ctx, resultGroup.divider == psd::SectionDivider::OpenFolder);
    REQUIRE(ctx, resultGroup.groupSection.has_value());
    CHECK_EQ(ctx, resultGroup.groupSection->name,
             std::string("</Layer group>"));
    REQUIRE(ctx, resultGroup.children.size() == 1U);
    CHECK_EQ(ctx, resultGroup.children[0].psdId, 51);
    CHECK_EQ(ctx, resultGroup.children[0].name, std::string("Child"));
}

PSD_TEST(writer_group_placeholder_does_not_change_display_name) {
    psd::Document document = grayDocument(2, 2, 8);
    document.mergedTransparency = false;

    psd::Layer group;
    group.psdId = 70;
    group.name = "Plain group";
    // No unicodeName: the synthesized bounding record must not inject a luni
    // placeholder that would override the closing record's Pascal name.
    group.kind = psd::LayerKind::Group;
    psd::Layer child;
    child.psdId = 71;
    child.name = "Child";
    child.unicodeName = "Child";
    child.rect = psd::Rect{0, 0, 1, 1};
    child.kind = psd::LayerKind::Pixel;
    child.channels.push_back(makeChannel(0, 1, 1, 8, bytesOf({9})));
    group.children.push_back(child);
    document.layers.push_back(group);

    psd::WriteOptions options;
    options.version = 1;
    options.writeComposite = false;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    REQUIRE(ctx, readBack->layers.size() == 1U);
    const auto& resultGroup = readBack->layers[0];
    CHECK_EQ(ctx, resultGroup.name, std::string("Plain group"));
    CHECK(ctx, resultGroup.unicodeName.empty());
    CHECK_EQ(ctx, resultGroup.displayName(), std::string("Plain group"));
    REQUIRE(ctx, resultGroup.groupSection.has_value());
    CHECK_EQ(ctx, resultGroup.groupSection->name,
             std::string("</Layer group>"));
    CHECK(ctx, resultGroup.groupSection->unicodeName.empty());
    REQUIRE(ctx, resultGroup.children.size() == 1U);
    CHECK_EQ(ctx, resultGroup.children[0].name, std::string("Child"));
}

PSD_TEST(writer_caller_composite_is_used_verbatim) {
    psd::Document document = grayDocument(2, 1, 8);
    psd::Layer layer;
    layer.psdId = 1;
    layer.name = "Layer";
    layer.rect = psd::Rect{0, 0, 1, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 2, 1, 8, bytesOf({0, 0})));
    document.layers.push_back(layer);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({0xAA, 0xBB})});

    psd::WriteOptions options;
    const auto first = writeThenRead(ctx, document, options);
    REQUIRE(ctx, first.has_value());
    REQUIRE(ctx, first->composite != nullptr);
    checkBytes(ctx, first->composite->channels[0].data->bytes,
               bytesOf({0xAA, 0xBB}), "caller composite");

    auto updatedComposite = mutableComposite(document);
    replaceBytes(updatedComposite->channels[0], bytesOf({0xCC, 0xDD}));
    document.composite = updatedComposite;
    const auto second = writeThenRead(ctx, document, options);
    REQUIRE(ctx, second.has_value());
    checkBytes(ctx, second->composite->channels[0].data->bytes,
               bytesOf({0xCC, 0xDD}), "updated composite");
}

PSD_TEST(writer_missing_composite_is_explicit) {
    psd::Document document = grayDocument(2, 1, 8);
    psd::Layer layer;
    layer.psdId = 1;
    layer.name = "Layer";
    layer.rect = psd::Rect{0, 0, 1, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 2, 1, 8, bytesOf({1, 2})));
    document.layers.push_back(layer);

    psd::WriteOptions options;
    options.writeComposite = true;
    expectWriteFailure(ctx, document, options, psd::ErrorCode::NotImplemented);

    options.writeComposite = false;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    CHECK(ctx, readBack->composite == nullptr);
    CHECK(ctx, readBack->diagnostics.count(
                   psd::DiagnosticCode::MissingComposite) >= 1U);
    REQUIRE(ctx, readBack->layers.size() == 1U);
    REQUIRE(ctx, readBack->layers[0].channels.size() == 1U);
    checkBytes(ctx, readBack->layers[0].channels[0].data->bytes,
               bytesOf({1, 2}), "composite-less layer");
}

PSD_TEST(writer_rejects_undecoded_and_zip_channels) {
    psd::Document document = grayDocument(1, 1, 8);
    psd::Layer layer;
    layer.psdId = 1;
    layer.name = "Layer";
    layer.rect = psd::Rect{0, 0, 1, 1};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 1, 1, 8, bytesOf({1})));
    document.layers.push_back(layer);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({1})});
    psd::WriteOptions options;

    auto zipLayer = document;
    zipLayer.layers[0].channels[0].compression = 2;
    zipLayer.layers[0].channels[0].data.reset();
    expectWriteFailure(ctx, zipLayer, options,
                       psd::ErrorCode::UnsupportedFeature);

    // A decoded ZIP channel is readable and complete, but the writer still
    // has no deflate encoder; the caller re-encodes by declaring raw or RLE.
    auto decodedZipLayer = document;
    decodedZipLayer.layers[0].channels[0].compression = 3;
    expectWriteFailure(ctx, decodedZipLayer, options,
                       psd::ErrorCode::UnsupportedFeature);

    auto missingLayer = document;
    missingLayer.layers[0].channels[0].data.reset();
    expectWriteFailure(ctx, missingLayer, options,
                       psd::ErrorCode::Malformed);

    auto zipComposite = document;
    auto zipCompositeImage = mutableComposite(zipComposite);
    zipCompositeImage->compression = 2;
    zipComposite.composite = zipCompositeImage;
    expectWriteFailure(ctx, zipComposite, options,
                       psd::ErrorCode::UnsupportedFeature);

    auto missingComposite = document;
    auto missingCompositeImage = mutableComposite(missingComposite);
    missingCompositeImage->channels[0].data.reset();
    missingComposite.composite = missingCompositeImage;
    expectWriteFailure(ctx, missingComposite, options,
                       psd::ErrorCode::Malformed);
}

PSD_TEST(writer_rejects_unsupported_features) {
    psd::Document document = grayDocument(1, 1, 8);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({0})});
    psd::WriteOptions options;

    auto depth32 = document;
    depth32.header.depth = 32;
    depth32.composite = makeComposite(depth32.header, 0, {0},
                                      {Bytes(4, std::byte{0})});
    expectWriteFailure(ctx, depth32, options,
                       psd::ErrorCode::UnsupportedFeature);

    options.depth = 16;
    expectWriteFailure(ctx, document, options,
                       psd::ErrorCode::UnsupportedFeature);

    options = {};
    options.version = 3;
    expectWriteFailure(ctx, document, options,
                       psd::ErrorCode::UnsupportedVersion);

    options = {};
    auto cmyk = document;
    cmyk.header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::CMYK);
    cmyk.header.channels = 4;
    expectWriteFailure(ctx, cmyk, options,
                       psd::ErrorCode::UnsupportedFeature);

    options = {};
    auto tooWide = document;
    tooWide.header.width = 30001;
    auto wideComposite = mutableComposite(tooWide);
    replaceDimensions(wideComposite->channels[0], 30001, 1);
    tooWide.composite = wideComposite;
    expectWriteFailure(ctx, tooWide, options,
                       psd::ErrorCode::InvalidHeader);

    psd::WriteOptions psb;
    psb.version = 2;
    // The same 30001-pixel canvas is valid in PSB. The composite has only one
    // sample byte, so this still fails, but not on the dimension limit.
    expectWriteFailure(ctx, tooWide, psb, psd::ErrorCode::Malformed);
}

PSD_TEST(writer_rejects_bad_geometry_and_masks) {
    psd::Document document = grayDocument(2, 2, 8);
    psd::Layer layer;
    layer.psdId = 1;
    layer.name = "Layer";
    layer.rect = psd::Rect{0, 0, 2, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 2, 2, 8, repeated(4, 1)));
    document.layers.push_back(layer);
    document.composite = makeComposite(document.header, 0, {0},
                                       {repeated(4, 2)});
    psd::WriteOptions options;

    auto negative = document;
    negative.layers[0].rect.right = -1;
    expectWriteFailure(ctx, negative, options, psd::ErrorCode::Malformed);

    auto wrongDims = document;
    replaceDimensions(wrongDims.layers[0].channels[0], 1, 2);
    expectWriteFailure(ctx, wrongDims, options, psd::ErrorCode::Malformed);

    auto wrongBytes = document;
    replaceBytes(wrongBytes.layers[0].channels[0], Bytes(2, std::byte{0}));
    expectWriteFailure(ctx, wrongBytes, options, psd::ErrorCode::Malformed);

    auto maskWithoutChannel = document;
    psd::Mask mask;
    mask.rect = psd::Rect{0, 0, 1, 1};
    maskWithoutChannel.layers[0].mask = mask;
    expectWriteFailure(ctx, maskWithoutChannel, options,
                       psd::ErrorCode::Malformed);

    auto realWithoutFlag = document;
    realWithoutFlag.layers[0].mask = mask;
    realWithoutFlag.layers[0].channels.push_back(
        makeChannel(-2, 1, 1, 8, bytesOf({0})));
    realWithoutFlag.layers[0].channels.push_back(
        makeChannel(-3, 1, 1, 8, bytesOf({0})));
    expectWriteFailure(ctx, realWithoutFlag, options,
                       psd::ErrorCode::Malformed);

    auto realWithoutChannel = document;
    psd::Mask realMask = mask;
    realMask.hasReal = true;
    realMask.realRect = psd::Rect{0, 0, 1, 1};
    realWithoutChannel.layers[0].mask = realMask;
    realWithoutChannel.layers[0].channels.push_back(
        makeChannel(-2, 1, 1, 8, bytesOf({0})));
    expectWriteFailure(ctx, realWithoutChannel, options,
                       psd::ErrorCode::Malformed);

    auto duplicateChannels = document;
    duplicateChannels.layers[0].channels.push_back(
        makeChannel(0, 2, 2, 8, repeated(4, 3)));
    expectWriteFailure(ctx, duplicateChannels, options,
                       psd::ErrorCode::Malformed);

    auto channelCountMismatch = document;
    auto mismatchComposite = mutableComposite(channelCountMismatch);
    mismatchComposite->channels.pop_back();
    channelCountMismatch.composite = mismatchComposite;
    expectWriteFailure(ctx, channelCountMismatch, options,
                       psd::ErrorCode::Malformed);

    auto compositeIdMismatch = document;
    compositeIdMismatch.header.channels = 2;
    auto idComposite = mutableComposite(compositeIdMismatch);
    idComposite->channels[0].id = -1;
    idComposite->channels.push_back(
        makeChannel(0, 2, 2, 8, repeated(4, 0)));
    compositeIdMismatch.composite = idComposite;
    expectWriteFailure(ctx, compositeIdMismatch, options,
                       psd::ErrorCode::Malformed);
}

PSD_TEST(writer_preserve_unknown_blocks) {
    psd::Document document = grayDocument(2, 1, 8);
    document.resolution = psd::Resolution{};
    document.resolution->horizontal = 144.0;
    document.resolution->vertical = 144.0;

    psd::Layer layer;
    layer.psdId = 1;
    layer.name = "Layer";
    layer.rect = psd::Rect{0, 0, 1, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 2, 1, 8, bytesOf({1, 2})));
    psd::AdditionalInfo layerTag;
    layerTag.key = {'a', 'b', 'c', 'd'};
    layerTag.data = bytesOf({8, 9});
    layer.additionalInfo.push_back(layerTag);
    document.layers.push_back(layer);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({3, 4})});

    psd::ResourceBlock resolutionResource;
    resolutionResource.id = 1005;
    resolutionResource.data = Bytes(16, std::byte{0});
    document.imageResources.push_back(resolutionResource);

    psd::ResourceBlock icc;
    icc.id = 1039;
    icc.data = bytesOf({0x49, 0x43, 0x43, 0x21, 0x55});
    document.imageResources.push_back(icc);

    psd::ResourceBlock versionInfo;
    versionInfo.id = 1057;
    versionInfo.data = bytesOf({1, 2, 3, 4});
    document.imageResources.push_back(versionInfo);

    psd::ResourceBlock unknown;
    unknown.id = 0x7F00;
    unknown.data = bytesOf({0x50, 0x53, 0x44});
    document.imageResources.push_back(unknown);

    psd::AdditionalInfo globalTag;
    globalTag.key = {'w', 'x', 'y', 'z'};
    globalTag.data = bytesOf({4, 5, 6, 7});
    document.globalAdditionalInfo.push_back(globalTag);

    psd::WriteOptions options;
    options.preserveUnknown = true;
    const auto preserved = writeThenRead(ctx, document, options);
    REQUIRE(ctx, preserved.has_value());
    REQUIRE(ctx, preserved->resolution.has_value());
    CHECK_EQ(ctx, static_cast<int>(preserved->resolution->horizontal), 144);
    CHECK(ctx, preserved->iccProfile() != nullptr);
    checkBytes(ctx, preserved->iccProfile()->data,
               bytesOf({0x49, 0x43, 0x43, 0x21, 0x55}), "icc");
    const auto* unknownResource = preserved->findResource(0x7F00);
    REQUIRE(ctx, unknownResource != nullptr);
    checkBytes(ctx, unknownResource->data, bytesOf({0x50, 0x53, 0x44}),
               "unknown resource");
    const auto* preservedVersionInfo = preserved->findResource(1057);
    REQUIRE(ctx, preservedVersionInfo != nullptr);
    checkBytes(ctx, preservedVersionInfo->data, bytesOf({1, 2, 3, 4}),
               "version info resource");
    const auto* global = findTag(preserved->globalAdditionalInfo, "wxyz");
    REQUIRE(ctx, global != nullptr);
    checkBytes(ctx, global->data, bytesOf({4, 5, 6, 7}), "global tag");
    REQUIRE(ctx, preserved->layers.size() == 1U);
    const auto* layerUnknown =
        findTag(preserved->layers[0].additionalInfo, "abcd");
    REQUIRE(ctx, layerUnknown != nullptr);
    checkBytes(ctx, layerUnknown->data, bytesOf({8, 9}), "layer tag");

    options.preserveUnknown = false;
    psd::Diagnostics diagnostics;
    const auto dropped = writeThenRead(ctx, document, options, nullptr,
                                       &diagnostics);
    REQUIRE(ctx, dropped.has_value());
    CHECK(ctx, dropped->findResource(0x7F00) == nullptr);
    CHECK(ctx, dropped->findResource(1057) == nullptr);
    CHECK(ctx, dropped->iccProfile() != nullptr);
    REQUIRE(ctx, dropped->resolution.has_value());
    CHECK_EQ(ctx, static_cast<int>(dropped->resolution->horizontal), 144);
    CHECK(ctx, findTag(dropped->globalAdditionalInfo, "wxyz") == nullptr);
    CHECK(ctx, findTag(dropped->layers[0].additionalInfo, "abcd") == nullptr);
    CHECK(ctx,
          diagnostics.count(psd::DiagnosticCode::PreservationDropped) >= 4U);
    for (const auto& diagnostic : diagnostics.items()) {
        CHECK(ctx, !diagnostic.message.empty());
    }
}

PSD_TEST(writer_empty_layer_and_missing_channel_error) {
    psd::Document document = grayDocument(2, 2, 8);
    psd::Layer empty;
    empty.psdId = 1;
    empty.name = "Empty";
    empty.rect = psd::Rect{0, 0, 0, 0};
    empty.kind = psd::LayerKind::Pixel;
    document.layers.push_back(empty);
    document.composite = makeComposite(document.header, 0, {0},
                                       {repeated(4, 0)});

    psd::WriteOptions options;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    REQUIRE(ctx, readBack->layers.size() == 1U);
    CHECK_EQ(ctx, readBack->layers[0].channels.size(), 0U);

    auto missing = document;
    missing.layers[0].rect = psd::Rect{0, 0, 2, 2};
    expectWriteFailure(ctx, missing, options, psd::ErrorCode::Malformed);
}

PSD_TEST(writer_real_mask_roundtrip) {
    psd::Document document = grayDocument(4, 4, 8);
    psd::Layer layer;
    layer.psdId = 60;
    layer.name = "Real mask";
    layer.unicodeName = "Real mask";
    layer.rect = psd::Rect{0, 0, 2, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 2, 2, 8, repeated(4, 10)));
    psd::Mask mask;
    mask.rect = psd::Rect{0, 0, 2, 2};
    mask.flags = 0x01;
    mask.hasReal = true;
    mask.realFlags = 0x02;
    mask.realUserBackground = 77;
    mask.realRect = psd::Rect{0, 0, 1, 1};
    layer.mask = mask;
    layer.channels.push_back(makeChannel(-2, 2, 2, 8, repeated(4, 100)));
    layer.channels.push_back(makeChannel(-3, 1, 1, 8, bytesOf({55})));
    document.layers.push_back(layer);
    document.composite = makeComposite(document.header, 0, {0},
                                       {repeated(16, 0)});

    psd::WriteOptions options;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    REQUIRE(ctx, readBack->layers.size() == 1U);
    const auto& result = readBack->layers[0];
    REQUIRE(ctx, result.mask.has_value());
    CHECK(ctx, result.mask->hasReal);
    CHECK_EQ(ctx, result.mask->flags, 0x01);
    CHECK_EQ(ctx, result.mask->realFlags, 0x02);
    CHECK_EQ(ctx, result.mask->realUserBackground, 77);
    CHECK_EQ(ctx, result.mask->realRect.bottom, 1);
    CHECK_EQ(ctx, result.mask->realRect.right, 1);
    const auto* user = findChannel(result.channels, -2);
    const auto* real = findChannel(result.channels, -3);
    REQUIRE(ctx, user != nullptr && user->decoded());
    REQUIRE(ctx, real != nullptr && real->decoded());
    CHECK_EQ(ctx, user->data->width, 2U);
    CHECK_EQ(ctx, real->data->width, 1U);
    CHECK_EQ(ctx, real->data->height, 1U);
    checkBytes(ctx, user->data->bytes, repeated(4, 100), "user mask");
    checkBytes(ctx, real->data->bytes, bytesOf({55}), "real mask");
}

PSD_TEST(writer_typed_layer_preservation) {
    psd::Document document = grayDocument(2, 2, 8);
    psd::Layer textLayer;
    textLayer.psdId = 70;
    textLayer.name = "Text";
    textLayer.rect = psd::Rect{0, 0, 0, 0};
    textLayer.kind = psd::LayerKind::Text;
    psd::AdditionalInfo textData;
    textData.key = {'T', 'y', 'S', 'h'};
    textData.data = bytesOf({1, 2, 3, 4});
    textLayer.additionalInfo.push_back(textData);
    document.layers.push_back(textLayer);
    document.composite = makeComposite(document.header, 0, {0},
                                       {repeated(4, 0)});

    psd::WriteOptions options;
    psd::Diagnostics diagnostics;
    const auto readBack = writeThenRead(ctx, document, options, nullptr,
                                        &diagnostics);
    REQUIRE(ctx, readBack.has_value());
    REQUIRE(ctx, readBack->layers.size() == 1U);
    CHECK(ctx, readBack->layers[0].kind == psd::LayerKind::Text);
    const auto* tag = findTag(readBack->layers[0].additionalInfo, "TySh");
    REQUIRE(ctx, tag != nullptr);
    checkBytes(ctx, tag->data, bytesOf({1, 2, 3, 4}), "text block");
    CHECK(ctx, diagnostics.count(
                   psd::DiagnosticCode::UnsupportedFeature) >= 1U);

    options.preserveUnknown = false;
    expectWriteFailure(ctx, document, options,
                       psd::ErrorCode::UnsupportedFeature);
}

PSD_TEST(writer_resolution_resource_is_synthesized) {
    psd::Document document = grayDocument(1, 1, 8);
    document.resolution = psd::Resolution{};
    document.resolution->horizontal = 72.0;
    document.resolution->vertical = 300.0;
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({1})});

    psd::WriteOptions options;
    const auto readBack = writeThenRead(ctx, document, options);
    REQUIRE(ctx, readBack.has_value());
    const auto* resource = readBack->findResource(1005);
    REQUIRE(ctx, resource != nullptr);
    CHECK_EQ(ctx, resource->data.size(), 16U);
    REQUIRE(ctx, readBack->resolution.has_value());
    CHECK_EQ(ctx, static_cast<int>(readBack->resolution->horizontal), 72);
    CHECK_EQ(ctx, static_cast<int>(readBack->resolution->vertical), 300);
}

PSD_TEST(writer_path_write_and_failure_atomicity) {
    psd::Document document = grayDocument(1, 1, 8);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({0x2A})});

    const std::filesystem::path directory =
        std::filesystem::current_path() / "psd-core-writer-test";
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    std::filesystem::create_directories(directory, ignored);
    const std::filesystem::path path = directory / "roundtrip.psd";
    std::filesystem::remove(path, ignored);

    psd::WriteOptions options;
    auto writeResult = psd::write(document, options, path);
    CHECK(ctx, writeResult.ok());
    CHECK(ctx, std::filesystem::exists(path));
    auto readResult = psd::read(path);
    REQUIRE(ctx, readResult.ok());
    REQUIRE(ctx, readResult.value().composite != nullptr);
    CHECK_EQ(ctx, readResult.value().composite->channels[0].data->sample8(0, 0),
             0x2A);

    {
        std::ofstream sentinel(path, std::ios::binary | std::ios::trunc);
        sentinel << "sentinel";
    }
    psd::Document invalid = document;
    invalid.composite.reset();
    auto failed = psd::write(invalid, options, path);
    CHECK(ctx, !failed.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::NotImplemented),
             static_cast<int>(failed.status().code));
    std::ifstream existing(path, std::ios::binary);
    std::string contents((std::istreambuf_iterator<char>(existing)),
                         std::istreambuf_iterator<char>());
    CHECK_EQ(ctx, contents, std::string("sentinel"));

    const std::filesystem::path missingDirectory =
        directory / "does-not-exist" / "file.psd";
    auto missingResult = psd::write(document, options, missingDirectory);
    CHECK(ctx, !missingResult.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::IoError),
             static_cast<int>(missingResult.status().code));
    CHECK(ctx, !std::filesystem::exists(missingDirectory));

    std::filesystem::remove_all(directory, ignored);
}

PSD_TEST(writer_stream_failure_reports_io_error) {
    psd::Document document = grayDocument(1, 1, 8);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({1})});
    FailingBuffer buffer;
    std::ostream output(&buffer);
    psd::WriteOptions options;
    const auto result = psd::write(document, options, output);
    CHECK(ctx, !result.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::IoError),
             static_cast<int>(result.status().code));
}

PSD_TEST(writer_reports_invalid_utf8_name) {
    psd::Document document = grayDocument(1, 1, 8);
    psd::Layer layer;
    layer.psdId = 1;
    layer.name = std::string("bad\x80name", 8);
    layer.unicodeName = layer.name;
    layer.rect = psd::Rect{0, 0, 1, 1};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 1, 1, 8, bytesOf({1})));
    document.layers.push_back(layer);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({1})});

    psd::Diagnostics diagnostics;
    psd::WriteOptions options;
    const auto readBack = writeThenRead(ctx, document, options, nullptr,
                                        &diagnostics);
    REQUIRE(ctx, readBack.has_value());
    CHECK(ctx, diagnostics.count(
                   psd::DiagnosticCode::UnrepresentableText) >= 1U);
    REQUIRE(ctx, readBack->layers.size() == 1U);
    CHECK(ctx, !readBack->layers[0].name.empty());
}
