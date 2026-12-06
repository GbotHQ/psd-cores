// SPDX-License-Identifier: BSD-2-Clause
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"
#include "writer_support.h"

#include <catch2/matchers/catch_matchers_string.hpp>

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
#include <string_view>
#include <utility>
#include <vector>

using namespace psdtest;

namespace {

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

} // namespace

TEST_CASE("writer_grayscale_8bit_raw", "[unit]") {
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
    layer.channels.push_back(
        makeChannel(-2, 2, 2, 8, bytesOf({10, 20, 30, 40})));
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
    const psd::Document doc = writeThenRead(document, options);
    CHECK(doc.header.depth == 8);
    CHECK(doc.header.width == 3U);
    CHECK(doc.header.height == 2U);
    CHECK(doc.header.colorMode ==
          static_cast<std::uint16_t>(psd::ColorMode::Grayscale));
    CHECK(doc.diagnostics.size() == 0U);
    REQUIRE(doc.layers.size() == 1U);
    const auto& resultLayer = doc.layers[0];
    CHECK(resultLayer.psdId == 42);
    CHECK(resultLayer.name == std::string("Gray base"));
    CHECK(resultLayer.unicodeName == std::string("Gray base"));
    CHECK(resultLayer.rect.top == 0);
    CHECK(resultLayer.rect.bottom == 2);
    CHECK(resultLayer.rect.right == 3);
    CHECK(resultLayer.opacity == 200);
    CHECK(resultLayer.fillOpacity == 128);
    CHECK(resultLayer.clipping == 1);
    CHECK(!resultLayer.visible());
    CHECK(psd::fourccToString(resultLayer.blendMode) == std::string("mul "));
    REQUIRE(resultLayer.mask.has_value());
    CHECK(resultLayer.mask->flags == 0x05);
    CHECK(resultLayer.mask->inverted());
    CHECK(resultLayer.mask->positionRelativeToLayer());
    const auto* gray = findChannel(resultLayer.channels, 0);
    const auto* maskChannel = findChannel(resultLayer.channels, -2);
    REQUIRE((gray != nullptr && gray->decoded()));
    REQUIRE((maskChannel != nullptr && maskChannel->decoded()));
    CHECK_BYTES_EQ(gray->data->bytes, bytesOf({1, 2, 3, 4, 5, 6}));
    CHECK_BYTES_EQ(maskChannel->data->bytes, bytesOf({10, 20, 30, 40}));
    const auto* customTag = findTag(resultLayer.additionalInfo, "abcd");
    REQUIRE(customTag != nullptr);
    CHECK_BYTES_EQ(customTag->data, bytesOf({0x11, 0x22, 0x33}));
    REQUIRE(doc.composite != nullptr);
    REQUIRE(doc.composite->channels.size() == 1U);
    CHECK_BYTES_EQ(doc.composite->channels[0].data->bytes,
                   bytesOf({7, 8, 9, 10, 11, 12}));
}

TEST_CASE("writer_rgb8_psb_rle_nested_group", "[unit]") {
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
    const psd::Document doc = writeThenRead(document, options, &encoded);
    CHECK(encoded.size() > 4U);
    CHECK(encoded.compare(0, 4, "8BPS") == 0);
    CHECK(static_cast<unsigned char>(encoded[4]) == 0U);
    CHECK(static_cast<unsigned char>(encoded[5]) == 2U);

    CHECK(doc.header.version == 2);
    CHECK(doc.header.isPsb());
    CHECK(doc.header.depth == 8);
    CHECK(doc.header.channels == 4);
    CHECK(doc.diagnostics.size() == 0U);
    REQUIRE(doc.layers.size() == 2U);
    const auto& resultOuter = doc.layers[0];
    CHECK(resultOuter.isGroup());
    CHECK(resultOuter.psdId == 1);
    CHECK(resultOuter.name == std::string("Outer"));
    CHECK(resultOuter.divider == psd::SectionDivider::ClosedFolder);
    CHECK(resultOuter.opacity == 180);
    CHECK(resultOuter.fillOpacity == 77);
    CHECK(psd::fourccToString(resultOuter.blendMode) == std::string("scrn"));
    REQUIRE(resultOuter.groupSection.has_value());
    REQUIRE(resultOuter.children.size() == 1U);
    const auto& resultInner = resultOuter.children[0];
    CHECK(resultInner.psdId == 2);
    CHECK(resultInner.rect.top == 1);
    CHECK(resultInner.rect.left == 1);
    CHECK(resultInner.rect.bottom == 3);
    CHECK(resultInner.rect.right == 4);
    REQUIRE(resultInner.channels.size() == 4U);
    for (const auto& channel : resultInner.channels) {
        CHECK(channel.compression == 1);
        REQUIRE(channel.decoded());
    }
    const auto* innerRed = findChannel(resultInner.channels, 0);
    REQUIRE((innerRed != nullptr && innerRed->decoded()));
    CHECK_BYTES_EQ(innerRed->data->bytes, bytesOf({1, 2, 3, 4, 5, 6}));
    const auto& resultTop = doc.layers[1];
    CHECK(resultTop.psdId == 3);
    CHECK(resultTop.rect.bottom == 4);
    CHECK(resultTop.rect.right == 5);
    const auto* topAlpha = findChannel(resultTop.channels, -1);
    REQUIRE((topAlpha != nullptr && topAlpha->decoded()));
    CHECK_BYTES_EQ(topAlpha->data->bytes, repeated(20, 240));
    REQUIRE(doc.composite != nullptr);
    CHECK(doc.composite->compression == 1);
    REQUIRE(doc.composite->channels.size() == 4U);
    CHECK_BYTES_EQ(doc.composite->channels[3].data->bytes, repeated(20, 200));
}

TEST_CASE("writer_16bit_raw_and_rle", "[unit]") {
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
    const psd::Document readRaw = writeThenRead(document, options, &encodedRaw);
    CHECK(readRaw.header.depth == 16);
    CHECK(readRaw.diagnostics.size() == 0U);
    REQUIRE(readRaw.layers.size() == 1U);
    const auto* gray = findChannel(readRaw.layers[0].channels, 0);
    REQUIRE((gray != nullptr && gray->decoded()));
    CHECK(gray->data->sample16(0, 0) == 0x0102);
    CHECK(gray->data->sample16(1, 1) == 0x0708);
    CHECK_BYTES_EQ(readRaw.composite->channels[0].data->bytes,
                   be16({0x1111, 0x2222, 0x3333, 0x4444}));
    CHECK(encodedRaw.find("Lr16") != std::string::npos);

    document.layers[0].channels[0].compression = 1;
    auto rleComposite = mutableComposite(document);
    rleComposite->compression = 1;
    rleComposite->channels[0].compression = 1;
    document.composite = rleComposite;
    std::string encodedRle;
    const psd::Document readRle = writeThenRead(document, options, &encodedRle);
    REQUIRE(readRle.layers.size() == 1U);
    const auto* rleGray = findChannel(readRle.layers[0].channels, 0);
    REQUIRE((rleGray != nullptr && rleGray->decoded()));
    CHECK(rleGray->compression == 1);
    CHECK_BYTES_EQ(rleGray->data->bytes,
                   be16({0x0102, 0x0304, 0x0506, 0x0708}));
    CHECK(readRle.composite->compression == 1);
    CHECK_BYTES_EQ(readRle.composite->channels[0].data->bytes,
                   be16({0x1111, 0x2222, 0x3333, 0x4444}));
}

TEST_CASE("writer_16bit_psb_roundtrip", "[unit]") {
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
    const psd::Document readBack = writeThenRead(document, options, &encoded);
    CHECK(readBack.header.version == 2);
    CHECK(readBack.header.depth == 16);
    CHECK(encoded.find("Lr16") != std::string::npos);
    REQUIRE(readBack.layers.size() == 1U);
    const auto* gray = findChannel(readBack.layers[0].channels, 0);
    REQUIRE((gray != nullptr && gray->decoded()));
    CHECK_BYTES_EQ(gray->data->bytes, be16({1, 2, 3, 4}));
}

TEST_CASE("writer_zero_layers_composite_only", "[unit]") {
    psd::Document document = grayDocument(1, 1, 8);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({0x7F})});

    psd::WriteOptions options;
    options.version = 1;
    const psd::Document readBack = writeThenRead(document, options);
    CHECK(readBack.layers.size() == 0U);
    CHECK(readBack.diagnostics.size() == 0U);
    REQUIRE(readBack.composite != nullptr);
    CHECK(readBack.composite->channels[0].data->sample8(0, 0) == 0x7F);

    options.version = 2;
    const psd::Document readPsb = writeThenRead(document, options);
    CHECK(readPsb.header.version == 2);
    CHECK(readPsb.layers.size() == 0U);
    REQUIRE(readPsb.composite != nullptr);
    CHECK(readPsb.composite->channels[0].data->sample8(0, 0) == 0x7F);
}

TEST_CASE("writer_group_without_bounding_record", "[unit]") {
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
    const psd::Document readBack = writeThenRead(document, options);
    REQUIRE(readBack.layers.size() == 1U);
    const auto& resultGroup = readBack.layers[0];
    CHECK(resultGroup.isGroup());
    CHECK(resultGroup.psdId == 50);
    CHECK(resultGroup.displayName() == std::string("手動"));
    CHECK(resultGroup.divider == psd::SectionDivider::OpenFolder);
    REQUIRE(resultGroup.groupSection.has_value());
    CHECK(resultGroup.groupSection->name == std::string("</Layer group>"));
    REQUIRE(resultGroup.children.size() == 1U);
    CHECK(resultGroup.children[0].psdId == 51);
    CHECK(resultGroup.children[0].name == std::string("Child"));
}

TEST_CASE("writer_group_placeholder_does_not_change_display_name", "[unit]") {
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
    const psd::Document readBack = writeThenRead(document, options);
    REQUIRE(readBack.layers.size() == 1U);
    const auto& resultGroup = readBack.layers[0];
    CHECK(resultGroup.name == std::string("Plain group"));
    CHECK(resultGroup.unicodeName.empty());
    CHECK(resultGroup.displayName() == std::string("Plain group"));
    REQUIRE(resultGroup.groupSection.has_value());
    CHECK(resultGroup.groupSection->name == std::string("</Layer group>"));
    CHECK(resultGroup.groupSection->unicodeName.empty());
    REQUIRE(resultGroup.children.size() == 1U);
    CHECK(resultGroup.children[0].name == std::string("Child"));
}

TEST_CASE("writer_caller_composite_is_used_verbatim", "[unit]") {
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
    const psd::Document first = writeThenRead(document, options);
    REQUIRE(first.composite != nullptr);
    CHECK_BYTES_EQ(first.composite->channels[0].data->bytes,
                   bytesOf({0xAA, 0xBB}));

    auto updatedComposite = mutableComposite(document);
    replaceBytes(updatedComposite->channels[0], bytesOf({0xCC, 0xDD}));
    document.composite = updatedComposite;
    const psd::Document second = writeThenRead(document, options);
    CHECK_BYTES_EQ(second.composite->channels[0].data->bytes,
                   bytesOf({0xCC, 0xDD}));
}

TEST_CASE("writer_missing_composite_is_explicit", "[unit]") {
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
    EXPECT_WRITE_FAILURE(document, options, psd::ErrorCode::NotImplemented);

    options.writeComposite = false;
    const psd::Document readBack = writeThenRead(document, options);
    CHECK(readBack.composite == nullptr);
    CHECK(readBack.diagnostics.count(
                   psd::DiagnosticCode::MissingComposite) >= 1U);
    REQUIRE(readBack.layers.size() == 1U);
    REQUIRE(readBack.layers[0].channels.size() == 1U);
    CHECK_BYTES_EQ(readBack.layers[0].channels[0].data->bytes, bytesOf({1, 2}));
}

TEST_CASE("writer_rejects_undecoded_channels", "[unit]") {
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

    // The compression is supported now, but a channel without decoded samples
    // cannot be encoded. ZIP writing itself is covered by
    // tests/test_writer_breadth.cpp.
    auto zipLayer = document;
    zipLayer.layers[0].channels[0].compression = 2;
    zipLayer.layers[0].channels[0].data.reset();
    EXPECT_WRITE_FAILURE(zipLayer, options, psd::ErrorCode::Malformed);

    auto predictedLayer = document;
    predictedLayer.layers[0].channels[0].compression = 3;
    predictedLayer.layers[0].channels[0].data.reset();
    EXPECT_WRITE_FAILURE(predictedLayer, options, psd::ErrorCode::Malformed);

    auto missingLayer = document;
    missingLayer.layers[0].channels[0].data.reset();
    EXPECT_WRITE_FAILURE(missingLayer, options, psd::ErrorCode::Malformed);

    auto zipComposite = document;
    auto zipCompositeImage = mutableComposite(zipComposite);
    zipCompositeImage->compression = 2;
    zipCompositeImage->channels[0].data.reset();
    zipComposite.composite = zipCompositeImage;
    EXPECT_WRITE_FAILURE(zipComposite, options, psd::ErrorCode::Malformed);

    auto missingComposite = document;
    auto missingCompositeImage = mutableComposite(missingComposite);
    missingCompositeImage->channels[0].data.reset();
    missingComposite.composite = missingCompositeImage;
    EXPECT_WRITE_FAILURE(missingComposite, options, psd::ErrorCode::Malformed);
}

TEST_CASE("writer_rejects_unsupported_features", "[unit]") {
    psd::Document document = grayDocument(1, 1, 8);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({0})});
    psd::WriteOptions options;

    // A depth change is rejected unless the caller asks for conversion.
    options.depth = 16;
    EXPECT_WRITE_FAILURE(document, options, psd::ErrorCode::UnsupportedFeature);

    options = {};
    options.version = 3;
    EXPECT_WRITE_FAILURE(document, options, psd::ErrorCode::UnsupportedVersion);

    // CMYK needs four color planes; a header claiming four with a one-channel
    // composite is invalid.
    options = {};
    auto cmyk = document;
    cmyk.header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::CMYK);
    cmyk.header.channels = 2;
    EXPECT_WRITE_FAILURE(cmyk, options, psd::ErrorCode::InvalidHeader);

    options = {};
    auto tooWide = document;
    tooWide.header.width = 30001;
    auto wideComposite = mutableComposite(tooWide);
    replaceDimensions(wideComposite->channels[0], 30001, 1);
    tooWide.composite = wideComposite;
    EXPECT_WRITE_FAILURE(tooWide, options, psd::ErrorCode::InvalidHeader);

    psd::WriteOptions psb;
    psb.version = 2;
    // The same 30001-pixel canvas is valid in PSB. The composite has only one
    // sample byte, so this still fails, but not on the dimension limit.
    EXPECT_WRITE_FAILURE(tooWide, psb, psd::ErrorCode::Malformed);
}

TEST_CASE("writer_rejects_bad_geometry_and_masks", "[unit]") {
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
    EXPECT_WRITE_FAILURE(negative, options, psd::ErrorCode::Malformed);

    auto wrongDims = document;
    replaceDimensions(wrongDims.layers[0].channels[0], 1, 2);
    EXPECT_WRITE_FAILURE(wrongDims, options, psd::ErrorCode::Malformed);

    auto wrongBytes = document;
    replaceBytes(wrongBytes.layers[0].channels[0], Bytes(2, std::byte{0}));
    EXPECT_WRITE_FAILURE(wrongBytes, options, psd::ErrorCode::Malformed);

    auto maskWithoutChannel = document;
    psd::Mask mask;
    mask.rect = psd::Rect{0, 0, 1, 1};
    maskWithoutChannel.layers[0].mask = mask;
    EXPECT_WRITE_FAILURE(maskWithoutChannel, options,
                         psd::ErrorCode::Malformed);

    auto realWithoutFlag = document;
    realWithoutFlag.layers[0].mask = mask;
    realWithoutFlag.layers[0].channels.push_back(
        makeChannel(-2, 1, 1, 8, bytesOf({0})));
    realWithoutFlag.layers[0].channels.push_back(
        makeChannel(-3, 1, 1, 8, bytesOf({0})));
    EXPECT_WRITE_FAILURE(realWithoutFlag, options, psd::ErrorCode::Malformed);

    auto realWithoutChannel = document;
    psd::Mask realMask = mask;
    realMask.hasReal = true;
    realMask.realRect = psd::Rect{0, 0, 1, 1};
    realWithoutChannel.layers[0].mask = realMask;
    realWithoutChannel.layers[0].channels.push_back(
        makeChannel(-2, 1, 1, 8, bytesOf({0})));
    EXPECT_WRITE_FAILURE(realWithoutChannel, options,
                         psd::ErrorCode::Malformed);

    auto duplicateChannels = document;
    duplicateChannels.layers[0].channels.push_back(
        makeChannel(0, 2, 2, 8, repeated(4, 3)));
    EXPECT_WRITE_FAILURE(duplicateChannels, options, psd::ErrorCode::Malformed);

    auto channelCountMismatch = document;
    auto mismatchComposite = mutableComposite(channelCountMismatch);
    mismatchComposite->channels.pop_back();
    channelCountMismatch.composite = mismatchComposite;
    EXPECT_WRITE_FAILURE(channelCountMismatch, options,
                         psd::ErrorCode::Malformed);

    auto compositeIdMismatch = document;
    compositeIdMismatch.header.channels = 2;
    auto idComposite = mutableComposite(compositeIdMismatch);
    idComposite->channels[0].id = -1;
    idComposite->channels.push_back(
        makeChannel(0, 2, 2, 8, repeated(4, 0)));
    compositeIdMismatch.composite = idComposite;
    EXPECT_WRITE_FAILURE(compositeIdMismatch, options,
                         psd::ErrorCode::Malformed);
}

TEST_CASE("writer_preserve_unknown_blocks", "[unit]") {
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
    const psd::Document preserved = writeThenRead(document, options);
    REQUIRE(preserved.resolution.has_value());
    CHECK(static_cast<int>(preserved.resolution->horizontal) == 144);
    CHECK(preserved.iccProfile() != nullptr);
    CHECK_BYTES_EQ(preserved.iccProfile()->data,
                   bytesOf({0x49, 0x43, 0x43, 0x21, 0x55}));
    const auto* unknownResource = preserved.findResource(0x7F00);
    REQUIRE(unknownResource != nullptr);
    CHECK_BYTES_EQ(unknownResource->data, bytesOf({0x50, 0x53, 0x44}));
    const auto* preservedVersionInfo = preserved.findResource(1057);
    REQUIRE(preservedVersionInfo != nullptr);
    CHECK_BYTES_EQ(preservedVersionInfo->data, bytesOf({1, 2, 3, 4}));
    const auto* global = findTag(preserved.globalAdditionalInfo, "wxyz");
    REQUIRE(global != nullptr);
    CHECK_BYTES_EQ(global->data, bytesOf({4, 5, 6, 7}));
    REQUIRE(preserved.layers.size() == 1U);
    const auto* layerUnknown =
        findTag(preserved.layers[0].additionalInfo, "abcd");
    REQUIRE(layerUnknown != nullptr);
    CHECK_BYTES_EQ(layerUnknown->data, bytesOf({8, 9}));

    options.preserveUnknown = false;
    psd::Diagnostics diagnostics;
    const psd::Document dropped =
        writeThenRead(document, options, nullptr, &diagnostics);
    CHECK(dropped.findResource(0x7F00) == nullptr);
    CHECK(dropped.findResource(1057) == nullptr);
    CHECK(dropped.iccProfile() != nullptr);
    REQUIRE(dropped.resolution.has_value());
    CHECK(static_cast<int>(dropped.resolution->horizontal) == 144);
    CHECK(findTag(dropped.globalAdditionalInfo, "wxyz") == nullptr);
    CHECK(findTag(dropped.layers[0].additionalInfo, "abcd") == nullptr);
    CHECK(diagnostics.count(psd::DiagnosticCode::PreservationDropped) >= 4U);
    for (const auto& diagnostic : diagnostics.items()) {
        CHECK(!diagnostic.message.empty());
    }
}

TEST_CASE("writer_empty_layer_and_missing_channel_error", "[unit]") {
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
    const psd::Document readBack = writeThenRead(document, options);
    REQUIRE(readBack.layers.size() == 1U);
    CHECK(readBack.layers[0].channels.size() == 0U);

    auto missing = document;
    missing.layers[0].rect = psd::Rect{0, 0, 2, 2};
    EXPECT_WRITE_FAILURE(missing, options, psd::ErrorCode::Malformed);
}

TEST_CASE("writer_real_mask_roundtrip", "[unit]") {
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
    const psd::Document readBack = writeThenRead(document, options);
    REQUIRE(readBack.layers.size() == 1U);
    const auto& result = readBack.layers[0];
    REQUIRE(result.mask.has_value());
    CHECK(result.mask->hasReal);
    CHECK(result.mask->flags == 0x01);
    CHECK(result.mask->realFlags == 0x02);
    CHECK(result.mask->realUserBackground == 77);
    CHECK(result.mask->realRect.bottom == 1);
    CHECK(result.mask->realRect.right == 1);
    const auto* user = findChannel(result.channels, -2);
    const auto* real = findChannel(result.channels, -3);
    REQUIRE((user != nullptr && user->decoded()));
    REQUIRE((real != nullptr && real->decoded()));
    CHECK(user->data->width == 2U);
    CHECK(real->data->width == 1U);
    CHECK(real->data->height == 1U);
    CHECK_BYTES_EQ(user->data->bytes, repeated(4, 100));
    CHECK_BYTES_EQ(real->data->bytes, bytesOf({55}));
}

TEST_CASE("writer_typed_layer_preservation", "[unit]") {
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
    const psd::Document readBack =
        writeThenRead(document, options, nullptr, &diagnostics);
    REQUIRE(readBack.layers.size() == 1U);
    CHECK(readBack.layers[0].kind == psd::LayerKind::Text);
    const auto* tag = findTag(readBack.layers[0].additionalInfo, "TySh");
    REQUIRE(tag != nullptr);
    CHECK_BYTES_EQ(tag->data, bytesOf({1, 2, 3, 4}));
    CHECK(diagnostics.count(
                   psd::DiagnosticCode::UnsupportedFeature) >= 1U);

    options.preserveUnknown = false;
    EXPECT_WRITE_FAILURE(document, options, psd::ErrorCode::UnsupportedFeature);
}

TEST_CASE("writer_resolution_resource_is_synthesized", "[unit]") {
    psd::Document document = grayDocument(1, 1, 8);
    document.resolution = psd::Resolution{};
    document.resolution->horizontal = 72.0;
    document.resolution->vertical = 300.0;
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({1})});

    psd::WriteOptions options;
    const psd::Document readBack = writeThenRead(document, options);
    const auto* resource = readBack.findResource(1005);
    REQUIRE(resource != nullptr);
    CHECK(resource->data.size() == 16U);
    REQUIRE(readBack.resolution.has_value());
    CHECK(static_cast<int>(readBack.resolution->horizontal) == 72);
    CHECK(static_cast<int>(readBack.resolution->vertical) == 300);
}

TEST_CASE("writer_path_write_and_failure_atomicity", "[unit]") {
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
    CHECK(writeResult.ok());
    CHECK(std::filesystem::exists(path));
    auto readResult = psd::read(path);
    REQUIRE(readResult.ok());
    REQUIRE(readResult.value().composite != nullptr);
    CHECK(readResult.value().composite->channels[0].data->sample8(0, 0) ==
          0x2A);

    {
        std::ofstream sentinel(path, std::ios::binary | std::ios::trunc);
        sentinel << "sentinel";
    }
    psd::Document invalid = document;
    invalid.composite.reset();
    auto failed = psd::write(invalid, options, path);
    CHECK(!failed.ok());
    CHECK(static_cast<int>(psd::ErrorCode::NotImplemented) ==
          static_cast<int>(failed.status().code));
    std::ifstream existing(path, std::ios::binary);
    std::string contents((std::istreambuf_iterator<char>(existing)),
                         std::istreambuf_iterator<char>());
    CHECK(contents == std::string("sentinel"));

    const std::filesystem::path missingDirectory =
        directory / "does-not-exist" / "file.psd";
    auto missingResult = psd::write(document, options, missingDirectory);
    CHECK(!missingResult.ok());
    CHECK(static_cast<int>(psd::ErrorCode::IoError) ==
          static_cast<int>(missingResult.status().code));
    CHECK(!std::filesystem::exists(missingDirectory));

    std::filesystem::remove_all(directory, ignored);
}

TEST_CASE("writer_stream_failure_reports_io_error", "[unit]") {
    psd::Document document = grayDocument(1, 1, 8);
    document.composite = makeComposite(document.header, 0, {0},
                                       {bytesOf({1})});
    FailingBuffer buffer;
    std::ostream output(&buffer);
    psd::WriteOptions options;
    const auto result = psd::write(document, options, output);
    CHECK(!result.ok());
    CHECK(static_cast<int>(psd::ErrorCode::IoError) ==
          static_cast<int>(result.status().code));
}

TEST_CASE("writer_reports_invalid_utf8_name", "[unit]") {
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
    const psd::Document readBack =
        writeThenRead(document, options, nullptr, &diagnostics);
    CHECK(diagnostics.count(
                   psd::DiagnosticCode::UnrepresentableText) >= 1U);
    REQUIRE(readBack.layers.size() == 1U);
    CHECK(!readBack.layers[0].name.empty());
}

#if !PSD_CORE_HAS_ZIP
TEST_CASE("writer_refuses_zip_channels_without_zlib", "[unit]") {
    // PSD_CORE_ENABLE_ZIP=OFF removes zlib, so the writer cannot deflate a
    // ZIP channel. It must refuse the request rather than store the samples
    // under a compression the file does not use (a different document) or
    // silently pick another one; raw and RLE still write, which is what a
    // no-zlib build is for. The read side of the same option is
    // zip_channels_report_unsupported_feature.
    psd::Document document = grayDocument(2, 1, 8);
    psd::Layer layer;
    layer.psdId = 1;
    layer.name = "Zip asked for";
    layer.rect = psd::Rect{0, 0, 1, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 2, 1, 8, bytesOf({1, 2})));
    document.layers.push_back(layer);
    document.composite =
        makeComposite(document.header, 0, {0}, {bytesOf({3, 4})});
    psd::WriteOptions options;

    const auto expectRefusal = [](const psd::Document& document,
                                  const psd::WriteOptions& options,
                                  std::string_view what) {
        INFO(what);
        const WriteOutcome outcome = runWrite(document, options);
        CHECK(!outcome.ok);
        CHECK(static_cast<int>(psd::ErrorCode::UnsupportedFeature) ==
              static_cast<int>(outcome.code));
        CHECK_THAT(outcome.message,
                   Catch::Matchers::ContainsSubstring("PSD_CORE_ENABLE_ZIP"));
        CHECK(outcome.bytes.empty());
    };

    for (const std::uint16_t compression : {2, 3}) {
        psd::Document zipLayer = document;
        zipLayer.layers[0].channels[0].compression = compression;
        expectRefusal(zipLayer, options,
                      "layer channel compression " +
                          std::to_string(compression) +
                          " cannot be written without zlib");

        psd::Document zipComposite = document;
        auto image = mutableComposite(zipComposite);
        image->compression = compression;
        image->channels[0].compression = compression;
        zipComposite.composite = image;
        expectRefusal(zipComposite, options,
                      "merged image compression " +
                          std::to_string(compression) +
                          " cannot be written without zlib");
    }

    // The same document writes as raw and RLE and reads back unchanged, so
    // "no ZIP" means "uncompressed output", not "the writer is broken".
    for (const std::uint16_t compression : {0, 1}) {
        INFO("writable compression: " << compression);
        psd::Document plain = document;
        plain.layers[0].channels[0].compression = compression;
        auto image = mutableComposite(plain);
        image->compression = compression;
        image->channels[0].compression = compression;
        plain.composite = image;

        const psd::Document back = writeThenRead(plain, options);
        REQUIRE(!back.layers.empty());
        const psd::Channel* channel = findChannel(back.layers[0].channels, 0);
        REQUIRE((channel != nullptr && channel->decoded()));
        CHECK(channel->compression == compression);
        CHECK_BYTES_EQ(channel->data->bytes, bytesOf({1, 2}));
        REQUIRE(back.composite != nullptr);
        CHECK(back.composite->compression == compression);
        REQUIRE(back.composite->channels.size() == 1U);
        CHECK_BYTES_EQ(back.composite->channels[0].data->bytes,
                       bytesOf({3, 4}));
    }
}
#endif
