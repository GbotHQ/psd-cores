// SPDX-License-Identifier: BSD-2-Clause
//
// Writer breadth: 32-bit documents, CMYK and Lab, Indexed/Duotone/
// Multichannel/Bitmap, ZIP and ZIP-with-prediction channel writing, and the
// documented sample-depth conversions. Every test round-trips through the
// reader and compares sample bytes, not just success codes.
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the cases
// are plain functions in one process: no event loop, no window. Sample depths
// and compressions are generated, so a failing combination names itself.
#include "fixture_util.h"
#include "psd/psd.h"
#include "writer_support.h"

#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace psdtest;

namespace {

[[nodiscard]] psd::Document document(psd::ColorMode mode,
                                     std::uint16_t channels,
                                     std::uint16_t depth, std::uint32_t width,
                                     std::uint32_t height) {
    psd::Document document;
    document.header.version = 1;
    document.header.colorMode = static_cast<std::uint16_t>(mode);
    document.header.channels = channels;
    document.header.depth = depth;
    document.header.width = width;
    document.header.height = height;
    return document;
}

} // namespace

TEST_CASE("writer_32bit_roundtrip_all_compressions", "[unit]") {
    psd::Document doc = document(psd::ColorMode::Grayscale, 1, 32, 3, 2);
    psd::Layer layer;
    layer.psdId = 11;
    layer.name = "Float";
    layer.rect = psd::Rect{0, 0, 2, 3};
    layer.kind = psd::LayerKind::Pixel;
    const Bytes samples =
        beFloat({0.0F, 0.5F, 1.0F, -0.25F, 2.5F, 1.0F / 3.0F});
    layer.channels.push_back(makeChannel(0, 3, 2, 32, samples));
    doc.layers.push_back(layer);
    doc.composite = makeComposite(doc.header, 0, {0}, {samples});

    // A no-zlib build writes raw and RLE only; the ZIP codes are refused by
    // writer_refuses_zip_channels_without_zlib, not silently downgraded.
#if PSD_CORE_HAS_ZIP
    const std::uint16_t compression = GENERATE(0, 1, 2, 3);
#else
    const std::uint16_t compression = GENERATE(0, 1);
#endif
    INFO("compression: " << compression);

    psd::Document compressed = doc;
    compressed.layers[0].channels[0].compression = compression;
    auto image = std::make_shared<psd::ImageData>(*doc.composite);
    image->compression = compression;
    image->channels[0].compression = compression;
    compressed.composite = image;

    psd::WriteOptions options;
    std::string encoded;
    const psd::Document readBack =
        writeThenRead(compressed, options, &encoded);
    CHECK(readBack.header.depth == 32);
    if (compression == 2) {
        CHECK(encoded.find("Lr32") != std::string::npos);
    }
    const auto* layerChannel = findChannel(readBack.layers[0].channels, 0);
    REQUIRE((layerChannel != nullptr && layerChannel->decoded()));
    CHECK(layerChannel->compression == compression);
    CHECK_BYTES_EQ(layerChannel->data->bytes, samples);
    const auto* composite = findComposite(readBack, 0);
    REQUIRE((composite != nullptr && composite->decoded()));
    CHECK(readBack.composite->compression == compression);
    CHECK_BYTES_EQ(composite->data->bytes, samples);
    // The float semantics are native: no clamping or linearization.
    CHECK(composite->data->sampleFloat(0, 0) == 0.0F);
    CHECK(composite->data->sampleFloat(1, 0) == 0.5F);
    CHECK(composite->data->sampleFloat(2, 0) == 1.0F);
    CHECK(composite->data->sampleFloat(0, 1) == -0.25F);
    CHECK(composite->data->sampleFloat(1, 1) == 2.5F);
}

TEST_CASE("writer_32bit_psb_uses_lr32", "[unit]") {
    psd::Document doc = document(psd::ColorMode::RGB, 3, 32, 2, 1);
    psd::Layer layer;
    layer.psdId = 12;
    layer.name = "PSB Float";
    layer.rect = psd::Rect{0, 0, 1, 2};
    layer.kind = psd::LayerKind::Pixel;
    Bytes plane;
    for (std::int16_t id = 0; id < 3; ++id) {
        const Bytes samples = beFloat({0.125F + id, 0.25F + id});
        layer.channels.push_back(
            makeChannel(id, 2, 1, 32, samples, kLosslessWriteCompression));
        plane.insert(plane.end(), samples.begin(), samples.end());
    }
    doc.layers.push_back(layer);
    doc.composite = makeComposite(
        doc.header, kLosslessWriteCompression, {0, 1, 2},
        {beFloat({0.5F, 0.5F}), beFloat({0.25F, 0.25F}),
         beFloat({0.125F, 0.125F})});

    psd::WriteOptions options;
    options.version = 2;
    std::string encoded;
    const psd::Document readBack = writeThenRead(doc, options, &encoded);
    CHECK(readBack.header.version == 2);
    CHECK(readBack.header.depth == 32);
    CHECK(encoded.find("Lr32") != std::string::npos);
    REQUIRE(!readBack.layers.empty());
    const auto* red = findChannel(readBack.layers[0].channels, 0);
    REQUIRE((red != nullptr && red->decoded()));
    CHECK(red->compression == kLosslessWriteCompression);
    CHECK(red->data->sampleFloat(0, 0) == 0.125F);
}

TEST_CASE("writer_cmyk_and_lab_roundtrip", "[unit]") {
    psd::Document cmyk = document(psd::ColorMode::CMYK, 5, 8, 2, 2);
    psd::Layer ink;
    ink.psdId = 21;
    ink.name = "Ink";
    ink.rect = psd::Rect{0, 0, 2, 2};
    ink.kind = psd::LayerKind::Pixel;
    for (std::int16_t id = 0; id < 4; ++id) {
        ink.channels.push_back(
            makeChannel(id, 2, 2, 8, repeated(4, 10 + id), 1));
    }
    ink.channels.push_back(makeChannel(-1, 2, 2, 8, repeated(4, 200), 1));
    cmyk.layers.push_back(ink);
    cmyk.composite = makeComposite(
        cmyk.header, 1, {0, 1, 2, 3, -1},
        {repeated(4, 1), repeated(4, 2), repeated(4, 3), repeated(4, 4),
         repeated(4, 250)});

    psd::WriteOptions options;
    const psd::Document back = writeThenRead(cmyk, options);
    CHECK(static_cast<int>(back.header.mode()) ==
          static_cast<int>(psd::ColorMode::CMYK));
    CHECK(back.header.channels == 5);
    CHECK(back.header.colorChannels() == 4);
    CHECK(back.mergedTransparency);
    REQUIRE(back.composite->channels.size() == 5U);
    const std::int16_t expectedIds[5] = {0, 1, 2, 3, -1};
    for (std::size_t index = 0; index < 5U; ++index) {
        CHECK(back.composite->channels[index].id == expectedIds[index]);
        CHECK(back.composite->channels[index].decoded());
    }
    const auto* black = findChannel(back.layers[0].channels, 3);
    REQUIRE((black != nullptr && black->decoded()));
    CHECK(black->data->sample8(0, 0) == 13);
    const auto* alpha = findChannel(back.layers[0].channels, -1);
    REQUIRE((alpha != nullptr && alpha->decoded()));
    CHECK(alpha->data->sample8(1, 1) == 200);

    psd::Document lab = document(psd::ColorMode::Lab, 3, 16, 2, 1);
    psd::Layer lightness;
    lightness.psdId = 22;
    lightness.name = "L";
    lightness.rect = psd::Rect{0, 0, 1, 2};
    lightness.kind = psd::LayerKind::Pixel;
    for (std::int16_t id = 0; id < 3; ++id) {
        lightness.channels.push_back(
            makeChannel(id, 2, 1, 16, be16({1000 + id, 60000 - id}), 1));
    }
    lab.layers.push_back(lightness);
    lab.composite = makeComposite(lab.header, kLosslessWriteCompression,
                                  {0, 1, 2},
                                  {be16({100, 200}), be16({300, 400}),
                                   be16({500, 600})});
    const psd::Document labBack = writeThenRead(lab, options);
    CHECK(static_cast<int>(labBack.header.mode()) ==
          static_cast<int>(psd::ColorMode::Lab));
    CHECK(labBack.header.depth == 16);
    const auto* a = findChannel(labBack.layers[0].channels, 1);
    REQUIRE((a != nullptr && a->decoded()));
    CHECK(a->data->sample16(0, 0) == 1001);
    CHECK(a->data->sample16(1, 0) == 59999);

    // A 32-bit Lab document with the narrowest codec this build has (ZIP
    // prediction when zlib is compiled in) proves the mode-agnostic sample
    // codec and the 32-bit layer path together.
    psd::Document lab32 = document(psd::ColorMode::Lab, 3, 32, 2, 1);
    psd::Layer floatLayer;
    floatLayer.psdId = 23;
    floatLayer.name = "Lab32";
    floatLayer.rect = psd::Rect{0, 0, 1, 2};
    floatLayer.kind = psd::LayerKind::Pixel;
    for (std::int16_t id = 0; id < 3; ++id) {
        floatLayer.channels.push_back(makeChannel(
            id, 2, 1, 32, beFloat({0.25F * id, 0.5F + 0.25F * id}),
            kLosslessWriteCompression));
    }
    lab32.layers.push_back(floatLayer);
    lab32.composite = makeComposite(
        lab32.header, kLosslessWriteCompression, {0, 1, 2},
        {beFloat({0.125F, 0.875F}), beFloat({0.25F, 0.75F}),
         beFloat({0.5F, 0.5F})});
    const psd::Document lab32Back = writeThenRead(lab32, options);
    CHECK(lab32Back.header.depth == 32);
    CHECK(lab32Back.diagnostics.count(
              psd::DiagnosticCode::UnsupportedBitDepth) == 1U);
    const auto* lab32Layer = findChannel(lab32Back.layers[0].channels, 2);
    REQUIRE((lab32Layer != nullptr && lab32Layer->decoded()));
    CHECK(lab32Layer->compression == kLosslessWriteCompression);
    CHECK(lab32Layer->data->sampleFloat(1, 0) == 1.0F);
    const auto* lab32Composite = findComposite(lab32Back, 1);
    REQUIRE((lab32Composite != nullptr && lab32Composite->decoded()));
    CHECK(lab32Composite->data->sampleFloat(1, 0) == 0.75F);
}

TEST_CASE("writer_converts_mask_channels", "[unit]") {
    psd::Document doc = document(psd::ColorMode::Grayscale, 1, 16, 2, 1);
    psd::Layer layer;
    layer.psdId = 71;
    layer.name = "Masked";
    layer.rect = psd::Rect{0, 0, 1, 2};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 2, 1, 16, be16({257, 65535})));
    layer.channels.push_back(makeChannel(-2, 2, 1, 16, be16({0, 32896})));
    psd::Mask mask;
    mask.rect = psd::Rect{0, 0, 1, 2};
    layer.mask = mask;
    doc.layers.push_back(layer);
    doc.composite = makeComposite(doc.header, 0, {0}, {be16({257, 65535})});

    psd::WriteOptions options;
    options.depth = 8;
    options.sampleConversion = psd::SampleConversion::Rescale;
    const psd::Document back = writeThenRead(doc, options);
    const auto* maskChannel = findChannel(back.layers[0].channels, -2);
    REQUIRE((maskChannel != nullptr && maskChannel->decoded()));
    CHECK_BYTES_EQ(maskChannel->data->bytes, bytesOf({0, 128}));
}

TEST_CASE("writer_indexed_palette_roundtrip", "[unit]") {
    const Bytes palette = [] {
        Bytes bytes(768);
        for (std::size_t index = 0; index < 256U; ++index) {
            bytes[index] = static_cast<std::byte>(index);
            bytes[256U + index] = static_cast<std::byte>((index * 5) & 0xFF);
            bytes[512U + index] = static_cast<std::byte>(255 - index);
        }
        return bytes;
    }();
    psd::Document doc = document(psd::ColorMode::Indexed, 1, 8, 3, 2);
    doc.colorModeData = palette;
    psd::Layer index;
    index.psdId = 31;
    index.name = "Indices";
    index.rect = psd::Rect{0, 0, 2, 3};
    index.kind = psd::LayerKind::Pixel;
    index.channels.push_back(
        makeChannel(0, 3, 2, 8, bytesOf({1, 2, 3, 4, 5, 6}), 1));
    doc.layers.push_back(index);
    doc.composite = makeComposite(doc.header, 1, {0},
                                  {bytesOf({9, 8, 7, 6, 5, 4})});

    psd::WriteOptions options;
    const psd::Document back = writeThenRead(doc, options);
    CHECK(back.colorModeData.size() == 768U);
    const auto table = back.indexedColorTable();
    REQUIRE(table.has_value());
    CHECK(table->entries[0][0] == 0);
    CHECK(table->entries[7][1] == 35);
    CHECK(table->entries[255][2] == 0);
    const auto* indices = findComposite(back, 0);
    REQUIRE((indices != nullptr && indices->decoded()));
    CHECK(indices->data->sample8(0, 0) == 9);

    psd::Document noPalette = doc;
    noPalette.colorModeData.clear();
    EXPECT_WRITE_FAILURE(noPalette, options, psd::ErrorCode::Malformed);
}

TEST_CASE("writer_duotone_and_multichannel_roundtrip", "[unit]") {
    psd::Document duotone = document(psd::ColorMode::Duotone, 1, 8, 2, 2);
    duotone.colorModeData = bytesOf({0, 0, 0, 1, 0xF0, 0x0D, 0x12, 0x34});
    psd::Layer tone;
    tone.psdId = 41;
    tone.name = "Tone";
    tone.rect = psd::Rect{0, 0, 2, 2};
    tone.kind = psd::LayerKind::Pixel;
    tone.channels.push_back(makeChannel(0, 2, 2, 8, repeated(4, 44)));
    duotone.layers.push_back(tone);
    duotone.composite =
        makeComposite(duotone.header, 0, {0}, {repeated(4, 99)});

    psd::WriteOptions options;
    psd::Diagnostics diagnostics;
    const psd::Document duotoneBack =
        writeThenRead(duotone, options, nullptr, &diagnostics);
    CHECK_BYTES_EQ(duotoneBack.colorModeData, duotone.colorModeData);
    CHECK(diagnostics.count(psd::DiagnosticCode::UnsupportedColorMode) == 1U);
    const auto* gray = findComposite(duotoneBack, 0);
    REQUIRE((gray != nullptr && gray->decoded()));
    CHECK(gray->data->sample8(1, 1) == 99);

    psd::Document multichannel =
        document(psd::ColorMode::Multichannel, 4, 16, 2, 2);
    psd::Layer spots;
    spots.psdId = 42;
    spots.name = "Spots";
    spots.rect = psd::Rect{0, 0, 2, 2};
    spots.kind = psd::LayerKind::Pixel;
    for (std::int16_t id = 0; id < 4; ++id) {
        spots.channels.push_back(
            makeChannel(id, 2, 2, 16, be16({id, id, id, id}), 1));
    }
    multichannel.layers.push_back(spots);
    multichannel.composite = makeComposite(
        multichannel.header, 1, {0, 1, 2, 3},
        {be16({10, 11, 12, 13}), be16({20, 21, 22, 23}),
         be16({30, 31, 32, 33}), be16({40, 41, 42, 43})});
    const psd::Document multiBack = writeThenRead(multichannel, options);
    CHECK(multiBack.header.colorChannels() == 4);
    CHECK(!multiBack.mergedTransparency);
    REQUIRE(multiBack.composite->channels.size() == 4U);
    for (std::size_t index = 0; index < 4U; ++index) {
        CHECK(multiBack.composite->channels[index].id ==
              static_cast<std::int16_t>(index));
    }
    const auto* spot = findComposite(multiBack, 2);
    REQUIRE((spot != nullptr && spot->decoded()));
    CHECK(spot->data->sample16(0, 0) == 30);
    CHECK(spot->data->sample16(1, 1) == 33);
}

TEST_CASE("writer_bitmap_roundtrip_packs_bits", "[unit]") {
    const std::uint16_t compression = GENERATE(0, 1);
    INFO("compression: " << compression);

    psd::Document doc = document(psd::ColorMode::Bitmap, 1, 1, 10, 3);
    psd::Layer bits;
    bits.psdId = 51;
    bits.name = "Bits";
    bits.rect = psd::Rect{0, 0, 3, 10};
    bits.kind = psd::LayerKind::Pixel;
    Bytes samples(30);
    for (std::size_t index = 0; index < samples.size(); ++index) {
        samples[index] = static_cast<std::byte>(index % 2);
    }
    bits.channels.push_back(makeChannel(0, 10, 3, 1, samples, compression));
    doc.layers.push_back(bits);
    Bytes compositeSamples(30);
    for (std::size_t index = 0; index < compositeSamples.size(); ++index) {
        compositeSamples[index] = static_cast<std::byte>((index / 3) % 2);
    }
    doc.composite = makeComposite(doc.header, compression, {0},
                                  {compositeSamples});

    psd::WriteOptions options;
    const psd::Document back = writeThenRead(doc, options);
    CHECK(back.header.depth == 1);
    const auto* layerBits = findChannel(back.layers[0].channels, 0);
    REQUIRE((layerBits != nullptr && layerBits->decoded()));
    CHECK(layerBits->compression == compression);
    CHECK_BYTES_EQ(layerBits->data->bytes, samples);
    const auto* merged = findComposite(back, 0);
    REQUIRE((merged != nullptr && merged->decoded()));
    CHECK_BYTES_EQ(merged->data->bytes, compositeSamples);
}

TEST_CASE("writer_bitmap_rejects_bad_samples", "[unit]") {
    psd::WriteOptions options;

    // 1-bit samples must be exactly one byte per sample; 2 is not a bit.
    psd::Document doc = document(psd::ColorMode::Bitmap, 1, 1, 4, 1);
    psd::Layer bits;
    bits.psdId = 52;
    bits.rect = psd::Rect{0, 0, 1, 4};
    bits.kind = psd::LayerKind::Pixel;
    bits.channels.push_back(makeChannel(0, 4, 1, 1, bytesOf({0, 2, 0, 1})));
    doc.layers.push_back(bits);
    doc.composite = makeComposite(doc.header, 0, {0}, {bytesOf({0, 1, 0, 1})});
    EXPECT_WRITE_FAILURE(doc, options, psd::ErrorCode::Malformed);

    // ZIP-compressing a 1-bit plane has no defined encoding.
    psd::Document zipped = document(psd::ColorMode::Bitmap, 1, 1, 4, 1);
    zipped.composite = makeComposite(zipped.header, 2, {0},
                                     {bytesOf({0, 1, 0, 1})});
    EXPECT_WRITE_FAILURE(zipped, options, psd::ErrorCode::UnsupportedFeature);
}

TEST_CASE("writer_depth_conversion_uses_documented_rounding", "[unit]") {
    // 8 -> 16: exact multiplication by 257.
    psd::Document eight = document(psd::ColorMode::Grayscale, 1, 8, 5, 1);
    const Bytes values = bytesOf({0, 1, 127, 128, 255});
    psd::Layer layer;
    layer.psdId = 61;
    layer.rect = psd::Rect{0, 0, 1, 5};
    layer.kind = psd::LayerKind::Pixel;
    layer.channels.push_back(makeChannel(0, 5, 1, 8, values));
    eight.layers.push_back(layer);
    eight.composite = makeComposite(eight.header, 0, {0}, {values});

    psd::WriteOptions options;
    options.depth = 16;
    options.sampleConversion = psd::SampleConversion::Rescale;
    const psd::Document wide = writeThenRead(eight, options);
    CHECK(wide.header.depth == 16);
    const auto* wideChannel = findComposite(wide, 0);
    REQUIRE((wideChannel != nullptr && wideChannel->decoded()));
    CHECK_BYTES_EQ(wideChannel->data->bytes,
                   be16({0, 257, 32639, 32896, 65535}));
    const auto* wideLayer = findChannel(wide.layers[0].channels, 0);
    REQUIRE((wideLayer != nullptr && wideLayer->decoded()));
    CHECK_BYTES_EQ(wideLayer->data->bytes,
                   be16({0, 257, 32639, 32896, 65535}));

    // 16 -> 8: nearest, (v + 128) / 257.
    psd::Document sixteen = document(psd::ColorMode::Grayscale, 1, 16, 9, 1);
    const Bytes samples = be16({0, 128, 129, 257, 385, 386, 642, 643, 65535});
    psd::Layer deep;
    deep.psdId = 62;
    deep.rect = psd::Rect{0, 0, 1, 9};
    deep.kind = psd::LayerKind::Pixel;
    deep.channels.push_back(makeChannel(0, 9, 1, 16, samples));
    sixteen.layers.push_back(deep);
    sixteen.composite = makeComposite(sixteen.header, 0, {0}, {samples});

    options = {};
    options.depth = 8;
    options.sampleConversion = psd::SampleConversion::Rescale;
    const psd::Document narrow = writeThenRead(sixteen, options);
    CHECK(narrow.header.depth == 8);
    const auto* narrowChannel = findComposite(narrow, 0);
    REQUIRE((narrowChannel != nullptr && narrowChannel->decoded()));
    CHECK_BYTES_EQ(narrowChannel->data->bytes,
                   bytesOf({0, 0, 1, 1, 1, 2, 2, 3, 255}));

    // 32 -> 8 and 32 -> 16: clamp, NaN to 0, round nearest.
    psd::Document floats = document(psd::ColorMode::Grayscale, 1, 32, 9, 1);
    const Bytes floatSamples = beFloat(
        {0.0F, 1.0F, 0.5F, 0.25F, -1.0F, 2.0F,
         std::numeric_limits<float>::quiet_NaN(),
         std::numeric_limits<float>::infinity(),
         std::numeric_limits<float>::quiet_NaN()});
    floats.composite = makeComposite(floats.header, 0, {0}, {floatSamples});

    options = {};
    options.depth = 8;
    options.sampleConversion = psd::SampleConversion::Rescale;
    const psd::Document reduced = writeThenRead(floats, options);
    const auto* eightBit = findComposite(reduced, 0);
    REQUIRE((eightBit != nullptr && eightBit->decoded()));
    CHECK_BYTES_EQ(eightBit->data->bytes,
                   bytesOf({0, 255, 128, 64, 0, 255, 0, 255, 0}));

    options.depth = 16;
    const psd::Document deeper = writeThenRead(floats, options);
    const auto* sixteenBit = findComposite(deeper, 0);
    REQUIRE((sixteenBit != nullptr && sixteenBit->decoded()));
    CHECK_BYTES_EQ(sixteenBit->data->bytes,
                   be16({0, 65535, 32768, 16384, 0, 65535, 0, 65535, 0}));
}

TEST_CASE("writer_depth_conversion_must_be_requested_and_defined", "[unit]") {
    psd::Document eight = document(psd::ColorMode::Grayscale, 1, 8, 1, 1);
    eight.composite = makeComposite(eight.header, 0, {0}, {bytesOf({7})});
    psd::WriteOptions options;
    options.depth = 16;
    EXPECT_WRITE_FAILURE(eight, options, psd::ErrorCode::UnsupportedFeature);

    options.sampleConversion = psd::SampleConversion::Rescale;
    options.depth = 32;
    EXPECT_WRITE_FAILURE(eight, options, psd::ErrorCode::UnsupportedFeature);

    // Converting a document to 1-bit has no defined rounding.
    psd::Document gray = document(psd::ColorMode::Grayscale, 1, 8, 1, 1);
    gray.composite = makeComposite(gray.header, 0, {0}, {bytesOf({7})});
    options = {};
    options.depth = 1;
    options.sampleConversion = psd::SampleConversion::Rescale;
    EXPECT_WRITE_FAILURE(gray, options, psd::ErrorCode::UnsupportedFeature);

    // Indexed documents are 8-bit by definition, so a converted depth is
    // rejected rather than producing a palette document with 16-bit indices.
    psd::Document indexed = document(psd::ColorMode::Indexed, 1, 8, 1, 1);
    indexed.colorModeData = Bytes(768);
    indexed.composite =
        makeComposite(indexed.header, 0, {0}, {bytesOf({0})});
    options = {};
    options.depth = 16;
    options.sampleConversion = psd::SampleConversion::Rescale;
    EXPECT_WRITE_FAILURE(indexed, options,
                         psd::ErrorCode::UnsupportedFeature);
}

TEST_CASE("writer_reencodes_zip_fixtures_without_loss", "[unit]") {
#if PSD_CORE_HAS_ZIP
    const std::string file =
        GENERATE(as<std::string>{}, "zip8_rgb.psd", "zip16_rgb.psd",
                 "zip32_rgb.psd", "zip8_gray.psd", "zip16_gray.psd");
    INFO("fixture: " << file);

    const psd::Document input = requireDocument(file);
    psd::WriteOptions options;
    options.version = input.header.version;
    std::string encoded;
    const psd::Document back = writeThenRead(input, options, &encoded);
    CHECK(back.header.depth == input.header.depth);
    CHECK(back.header.colorMode == input.header.colorMode);
    CHECK(back.header.channels == input.header.channels);
    CHECK(back.composite->compression == input.composite->compression);
    REQUIRE(back.composite->channels.size() ==
            input.composite->channels.size());
    for (std::size_t index = 0; index < input.composite->channels.size();
         ++index) {
        const auto& expected = input.composite->channels[index];
        const auto& actual = back.composite->channels[index];
        CHECK(actual.id == expected.id);
        CHECK(actual.compression == expected.compression);
        REQUIRE(actual.decoded());
        CHECK_BYTES_EQ(actual.data->bytes, expected.data->bytes);
    }
    // The reader exposes the layer tree; compare every decoded layer
    // channel by id and bytes, in order.
    std::vector<const psd::Layer*> expectedLayers;
    std::vector<const psd::Layer*> actualLayers;
    const auto collect = [](const std::vector<psd::Layer>& layers,
                            auto&& self,
                            std::vector<const psd::Layer*>& out) -> void {
        for (const auto& layer : layers) {
            out.push_back(&layer);
            self(layer.children, self, out);
        }
    };
    collect(input.layers, collect, expectedLayers);
    collect(back.layers, collect, actualLayers);
    REQUIRE(expectedLayers.size() == actualLayers.size());
    for (std::size_t index = 0; index < expectedLayers.size(); ++index) {
        const auto& expected = expectedLayers[index]->channels;
        const auto& actual = actualLayers[index]->channels;
        REQUIRE(actual.size() == expected.size());
        for (std::size_t channelIndex = 0; channelIndex < expected.size();
             ++channelIndex) {
            CHECK(actual[channelIndex].id == expected[channelIndex].id);
            CHECK(actual[channelIndex].compression ==
                  expected[channelIndex].compression);
            if (expected[channelIndex].decoded()) {
                REQUIRE(actual[channelIndex].decoded());
                CHECK_BYTES_EQ(actual[channelIndex].data->bytes,
                               expected[channelIndex].data->bytes);
            }
        }
    }
#else
    // Without zlib the fixtures do not decode, so there are no ZIP channels to
    // re-encode; zip_channels_report_unsupported_feature asserts that failure.
    SUCCEED("no zlib: no decoded ZIP channels to re-encode");
#endif
}

TEST_CASE("writer_converted_depth_rescales_every_channel", "[unit]") {
    const psd::Document input = requireDocument("rgb16_rle.psd");
    psd::WriteOptions options;
    options.depth = 8;
    options.sampleConversion = psd::SampleConversion::Rescale;
    const psd::Document back = writeThenRead(input, options);
    CHECK(back.header.depth == 8);
    REQUIRE(back.composite != nullptr);
    for (std::size_t index = 0; index < back.composite->channels.size();
         ++index) {
        const auto& source = input.composite->channels[index];
        const auto& converted = back.composite->channels[index];
        CHECK(converted.id == source.id);
        REQUIRE(converted.decoded());
        REQUIRE(converted.data->bytes.size() ==
                source.data->bytes.size() / 2U);
        // Every converted sample is round(v16 / 257).
        for (std::size_t sample = 0; sample < converted.data->bytes.size();
             ++sample) {
            const auto sourceValue = static_cast<std::uint16_t>(
                (std::to_integer<std::uint8_t>(
                     source.data->bytes[sample * 2U])
                 << 8U) |
                std::to_integer<std::uint8_t>(
                    source.data->bytes[sample * 2U + 1U]));
            const std::uint8_t expected = static_cast<std::uint8_t>(
                (static_cast<std::uint32_t>(sourceValue) + 128U) / 257U);
            CHECK(std::to_integer<std::uint8_t>(
                      converted.data->bytes[sample]) == expected);
        }
    }
}

TEST_CASE("writer_new_mode_documents_need_valid_channels", "[unit]") {
    psd::WriteOptions options;

    // A CMYK header with fewer than four color planes cannot be written.
    psd::Document cmyk = document(psd::ColorMode::CMYK, 3, 8, 1, 1);
    cmyk.composite = makeComposite(cmyk.header, 0, {0, 1, 2},
                                   {bytesOf({1}), bytesOf({2}), bytesOf({3})});
    EXPECT_WRITE_FAILURE(cmyk, options, psd::ErrorCode::InvalidHeader);

    // A multichannel composite channel id must keep its plane index: there is
    // no transparency plane to rename.
    psd::Document multi = document(psd::ColorMode::Multichannel, 2, 8, 1, 1);
    multi.composite = makeComposite(multi.header, 0, {0, -1},
                                    {bytesOf({1}), bytesOf({2})});
    EXPECT_WRITE_FAILURE(multi, options, psd::ErrorCode::Malformed);

    // A channel whose samples are not the document depth is not silently
    // reinterpreted.
    psd::Document gray = document(psd::ColorMode::Grayscale, 1, 16, 1, 1);
    auto wrongDepth = makeComposite(gray.header, 0, {0}, {be16({1})});
    wrongDepth->channels[0].data = makeData(1, 1, 8, bytesOf({1}));
    gray.composite = wrongDepth;
    EXPECT_WRITE_FAILURE(gray, options, psd::ErrorCode::Malformed);
}
