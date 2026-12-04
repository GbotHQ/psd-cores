// SPDX-License-Identifier: BSD-2-Clause
//
// Writer breadth: 32-bit documents, CMYK and Lab, Indexed/Duotone/
// Multichannel/Bitmap, ZIP and ZIP-with-prediction channel writing, and the
// documented sample-depth conversions. Every test round-trips through the
// reader and compares sample bytes, not just success codes.
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <array>
#include <bit>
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

[[nodiscard]] Bytes beFloat(std::initializer_list<float> values) {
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

[[nodiscard]] std::shared_ptr<psd::ImageData>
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

struct WriteOutcome {
    bool ok = false;
    psd::ErrorCode code = psd::ErrorCode::None;
    std::string message;
    std::string bytes;
    psd::Diagnostics diagnostics;
};

[[nodiscard]] WriteOutcome runWrite(const psd::Document& document,
                                    const psd::WriteOptions& options) {
    std::ostringstream output;
    WriteOutcome outcome;
    const auto result =
        psd::write(document, options, output, &outcome.diagnostics);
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
    std::ostringstream output;
    psd::Diagnostics local;
    const auto result =
        psd::write(document, options, output, diagnostics != nullptr
                                                    ? diagnostics
                                                    : &local);
    if (!result.ok()) {
        ctx.fail(std::string("write failed: ") +
                     psd::errorCodeName(result.status().code) + ": " +
                     result.status().message,
                 __FILE__, __LINE__);
        return std::nullopt;
    }
    if (encoded != nullptr) {
        *encoded = output.str();
    }
    return readBytes(ctx, output.str());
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

[[nodiscard]] const psd::Channel* findChannel(
    const std::vector<psd::Channel>& channels, std::int16_t id) {
    for (const auto& channel : channels) {
        if (channel.id == id) {
            return &channel;
        }
    }
    return nullptr;
}

[[nodiscard]] const psd::Channel* findComposite(const psd::Document& document,
                                                std::int16_t id) {
    return document.composite != nullptr ? document.composite->find(id)
                                         : nullptr;
}

} // namespace

PSD_TEST(writer_32bit_roundtrip_all_compressions) {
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

    for (const std::uint16_t compression : {0, 1, 2, 3}) {
        psd::Document compressed = doc;
        compressed.layers[0].channels[0].compression = compression;
        auto image = std::make_shared<psd::ImageData>(*doc.composite);
        image->compression = compression;
        image->channels[0].compression = compression;
        compressed.composite = image;

        psd::WriteOptions options;
        std::string encoded;
        const auto readBack =
            writeThenRead(ctx, compressed, options, &encoded);
        REQUIRE(ctx, readBack.has_value());
        CHECK_EQ(ctx, readBack->header.depth, 32);
        if (compression == 2) {
            CHECK(ctx, encoded.find("Lr32") != std::string::npos);
        }
        const auto* layerChannel =
            findChannel(readBack->layers[0].channels, 0);
        REQUIRE(ctx, layerChannel != nullptr && layerChannel->decoded());
        CHECK_EQ(ctx, layerChannel->compression, compression);
        checkBytes(ctx, layerChannel->data->bytes, samples, "32-bit layer");
        const auto* composite = findComposite(*readBack, 0);
        REQUIRE(ctx, composite != nullptr && composite->decoded());
        CHECK_EQ(ctx, readBack->composite->compression, compression);
        checkBytes(ctx, composite->data->bytes, samples, "32-bit composite");
        // The float semantics are native: no clamping or linearization.
        CHECK_EQ(ctx, composite->data->sampleFloat(0, 0), 0.0F);
        CHECK_EQ(ctx, composite->data->sampleFloat(1, 0), 0.5F);
        CHECK_EQ(ctx, composite->data->sampleFloat(2, 0), 1.0F);
        CHECK_EQ(ctx, composite->data->sampleFloat(0, 1), -0.25F);
        CHECK_EQ(ctx, composite->data->sampleFloat(1, 1), 2.5F);
    }
}

PSD_TEST(writer_32bit_psb_uses_lr32) {
    psd::Document doc = document(psd::ColorMode::RGB, 3, 32, 2, 1);
    psd::Layer layer;
    layer.psdId = 12;
    layer.name = "PSB Float";
    layer.rect = psd::Rect{0, 0, 1, 2};
    layer.kind = psd::LayerKind::Pixel;
    Bytes plane;
    for (std::int16_t id = 0; id < 3; ++id) {
        const Bytes samples = beFloat({0.125F + id, 0.25F + id});
        layer.channels.push_back(makeChannel(id, 2, 1, 32, samples, 3));
        plane.insert(plane.end(), samples.begin(), samples.end());
    }
    doc.layers.push_back(layer);
    doc.composite = makeComposite(
        doc.header, 3, {0, 1, 2},
        {beFloat({0.5F, 0.5F}), beFloat({0.25F, 0.25F}),
         beFloat({0.125F, 0.125F})});

    psd::WriteOptions options;
    options.version = 2;
    std::string encoded;
    const auto readBack = writeThenRead(ctx, doc, options, &encoded);
    REQUIRE(ctx, readBack.has_value());
    CHECK_EQ(ctx, readBack->header.version, 2);
    CHECK_EQ(ctx, readBack->header.depth, 32);
    CHECK(ctx, encoded.find("Lr32") != std::string::npos);
    REQUIRE(ctx, !readBack->layers.empty());
    const auto* red = findChannel(readBack->layers[0].channels, 0);
    REQUIRE(ctx, red != nullptr && red->decoded());
    CHECK_EQ(ctx, red->compression, 3);
    CHECK_EQ(ctx, red->data->sampleFloat(0, 0), 0.125F);
}

PSD_TEST(writer_cmyk_and_lab_roundtrip) {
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
    const auto back = writeThenRead(ctx, cmyk, options);
    REQUIRE(ctx, back.has_value());
    CHECK_EQ(ctx, static_cast<int>(back->header.mode()),
             static_cast<int>(psd::ColorMode::CMYK));
    CHECK_EQ(ctx, back->header.channels, 5);
    CHECK_EQ(ctx, back->header.colorChannels(), 4);
    CHECK(ctx, back->mergedTransparency);
    REQUIRE(ctx, back->composite->channels.size() == 5U);
    const std::int16_t expectedIds[5] = {0, 1, 2, 3, -1};
    for (std::size_t index = 0; index < 5U; ++index) {
        CHECK_EQ(ctx, back->composite->channels[index].id, expectedIds[index]);
        CHECK(ctx, back->composite->channels[index].decoded());
    }
    const auto* black = findChannel(back->layers[0].channels, 3);
    REQUIRE(ctx, black != nullptr && black->decoded());
    CHECK_EQ(ctx, black->data->sample8(0, 0), 13);
    const auto* alpha = findChannel(back->layers[0].channels, -1);
    REQUIRE(ctx, alpha != nullptr && alpha->decoded());
    CHECK_EQ(ctx, alpha->data->sample8(1, 1), 200);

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
    lab.composite = makeComposite(
        lab.header, 2, {0, 1, 2},
        {be16({100, 200}), be16({300, 400}), be16({500, 600})});
    const auto labBack = writeThenRead(ctx, lab, options);
    REQUIRE(ctx, labBack.has_value());
    CHECK_EQ(ctx, static_cast<int>(labBack->header.mode()),
             static_cast<int>(psd::ColorMode::Lab));
    CHECK_EQ(ctx, labBack->header.depth, 16);
    const auto* a = findChannel(labBack->layers[0].channels, 1);
    REQUIRE(ctx, a != nullptr && a->decoded());
    CHECK_EQ(ctx, a->data->sample16(0, 0), 1001);
    CHECK_EQ(ctx, a->data->sample16(1, 0), 59999);

    // A 32-bit Lab document with ZIP prediction proves the mode-agnostic
    // sample codec and the 32-bit layer path together.
    psd::Document lab32 = document(psd::ColorMode::Lab, 3, 32, 2, 1);
    psd::Layer floatLayer;
    floatLayer.psdId = 23;
    floatLayer.name = "Lab32";
    floatLayer.rect = psd::Rect{0, 0, 1, 2};
    floatLayer.kind = psd::LayerKind::Pixel;
    for (std::int16_t id = 0; id < 3; ++id) {
        floatLayer.channels.push_back(makeChannel(
            id, 2, 1, 32, beFloat({0.25F * id, 0.5F + 0.25F * id}), 3));
    }
    lab32.layers.push_back(floatLayer);
    lab32.composite = makeComposite(
        lab32.header, 3, {0, 1, 2},
        {beFloat({0.125F, 0.875F}), beFloat({0.25F, 0.75F}),
         beFloat({0.5F, 0.5F})});
    const auto lab32Back = writeThenRead(ctx, lab32, options);
    REQUIRE(ctx, lab32Back.has_value());
    CHECK_EQ(ctx, lab32Back->header.depth, 32);
    CHECK_EQ(ctx, lab32Back->diagnostics.count(
                     psd::DiagnosticCode::UnsupportedBitDepth),
             1U);
    const auto* lab32Layer = findChannel(lab32Back->layers[0].channels, 2);
    REQUIRE(ctx, lab32Layer != nullptr && lab32Layer->decoded());
    CHECK_EQ(ctx, lab32Layer->compression, 3);
    CHECK_EQ(ctx, lab32Layer->data->sampleFloat(1, 0), 1.0F);
    const auto* lab32Composite = findComposite(*lab32Back, 1);
    REQUIRE(ctx, lab32Composite != nullptr && lab32Composite->decoded());
    CHECK_EQ(ctx, lab32Composite->data->sampleFloat(1, 0), 0.75F);
}

PSD_TEST(writer_converts_mask_channels) {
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
    const auto back = writeThenRead(ctx, doc, options);
    REQUIRE(ctx, back.has_value());
    const auto* maskChannel = findChannel(back->layers[0].channels, -2);
    REQUIRE(ctx, maskChannel != nullptr && maskChannel->decoded());
    checkBytes(ctx, maskChannel->data->bytes, bytesOf({0, 128}),
               "converted mask");
}

PSD_TEST(writer_indexed_palette_roundtrip) {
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
    index.channels.push_back(makeChannel(0, 3, 2, 8, bytesOf({1, 2, 3, 4, 5, 6}), 1));
    doc.layers.push_back(index);
    doc.composite = makeComposite(doc.header, 1, {0},
                                  {bytesOf({9, 8, 7, 6, 5, 4})});

    psd::WriteOptions options;
    const auto back = writeThenRead(ctx, doc, options);
    REQUIRE(ctx, back.has_value());
    CHECK_EQ(ctx, back->colorModeData.size(), 768U);
    const auto table = back->indexedColorTable();
    REQUIRE(ctx, table.has_value());
    CHECK_EQ(ctx, table->entries[0][0], 0);
    CHECK_EQ(ctx, table->entries[7][1], 35);
    CHECK_EQ(ctx, table->entries[255][2], 0);
    const auto* indices = findComposite(*back, 0);
    REQUIRE(ctx, indices != nullptr && indices->decoded());
    CHECK_EQ(ctx, indices->data->sample8(0, 0), 9);

    psd::Document noPalette = doc;
    noPalette.colorModeData.clear();
    expectWriteFailure(ctx, noPalette, options, psd::ErrorCode::Malformed);
}

PSD_TEST(writer_duotone_and_multichannel_roundtrip) {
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
    const auto duotoneBack =
        writeThenRead(ctx, duotone, options, nullptr, &diagnostics);
    REQUIRE(ctx, duotoneBack.has_value());
    checkBytes(ctx, duotoneBack->colorModeData, duotone.colorModeData,
               "duotone color mode data");
    CHECK_EQ(ctx, diagnostics.count(psd::DiagnosticCode::UnsupportedColorMode),
             1U);
    const auto* gray = findComposite(*duotoneBack, 0);
    REQUIRE(ctx, gray != nullptr && gray->decoded());
    CHECK_EQ(ctx, gray->data->sample8(1, 1), 99);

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
    const auto multiBack = writeThenRead(ctx, multichannel, options);
    REQUIRE(ctx, multiBack.has_value());
    CHECK_EQ(ctx, multiBack->header.colorChannels(), 4);
    CHECK(ctx, !multiBack->mergedTransparency);
    REQUIRE(ctx, multiBack->composite->channels.size() == 4U);
    for (std::size_t index = 0; index < 4U; ++index) {
        CHECK_EQ(ctx, multiBack->composite->channels[index].id,
                 static_cast<std::int16_t>(index));
    }
    const auto* spot = findComposite(*multiBack, 2);
    REQUIRE(ctx, spot != nullptr && spot->decoded());
    CHECK_EQ(ctx, spot->data->sample16(0, 0), 30);
    CHECK_EQ(ctx, spot->data->sample16(1, 1), 33);
}

PSD_TEST(writer_bitmap_roundtrip_packs_bits) {
    for (const std::uint16_t compression : {0, 1}) {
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
            compositeSamples[index] =
                static_cast<std::byte>((index / 3) % 2);
        }
        doc.composite = makeComposite(doc.header, compression, {0},
                                      {compositeSamples});

        psd::WriteOptions options;
        const auto back = writeThenRead(ctx, doc, options);
        REQUIRE(ctx, back.has_value());
        CHECK_EQ(ctx, back->header.depth, 1);
        const auto* layerBits = findChannel(back->layers[0].channels, 0);
        REQUIRE(ctx, layerBits != nullptr && layerBits->decoded());
        CHECK_EQ(ctx, layerBits->compression, compression);
        checkBytes(ctx, layerBits->data->bytes, samples, "1-bit layer");
        const auto* merged = findComposite(*back, 0);
        REQUIRE(ctx, merged != nullptr && merged->decoded());
        checkBytes(ctx, merged->data->bytes, compositeSamples,
                   "1-bit composite");
    }

    psd::Document doc = document(psd::ColorMode::Bitmap, 1, 1, 4, 1);
    psd::Layer bits;
    bits.psdId = 52;
    bits.rect = psd::Rect{0, 0, 1, 4};
    bits.kind = psd::LayerKind::Pixel;
    bits.channels.push_back(makeChannel(0, 4, 1, 1, bytesOf({0, 2, 0, 1})));
    doc.layers.push_back(bits);
    doc.composite = makeComposite(doc.header, 0, {0}, {bytesOf({0, 1, 0, 1})});
    psd::WriteOptions options;
    expectWriteFailure(ctx, doc, options, psd::ErrorCode::Malformed);

    psd::Document zipped = document(psd::ColorMode::Bitmap, 1, 1, 4, 1);
    zipped.composite = makeComposite(zipped.header, 2, {0},
                                     {bytesOf({0, 1, 0, 1})});
    expectWriteFailure(ctx, zipped, options,
                       psd::ErrorCode::UnsupportedFeature);
}

PSD_TEST(writer_depth_conversion_uses_documented_rounding) {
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
    const auto wide = writeThenRead(ctx, eight, options);
    REQUIRE(ctx, wide.has_value());
    CHECK_EQ(ctx, wide->header.depth, 16);
    const auto* wideChannel = findComposite(*wide, 0);
    REQUIRE(ctx, wideChannel != nullptr && wideChannel->decoded());
    checkBytes(ctx, wideChannel->data->bytes,
               be16({0, 257, 32639, 32896, 65535}), "8->16 composite");
    const auto* wideLayer = findChannel(wide->layers[0].channels, 0);
    REQUIRE(ctx, wideLayer != nullptr && wideLayer->decoded());
    checkBytes(ctx, wideLayer->data->bytes,
               be16({0, 257, 32639, 32896, 65535}), "8->16 layer");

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
    const auto narrow = writeThenRead(ctx, sixteen, options);
    REQUIRE(ctx, narrow.has_value());
    CHECK_EQ(ctx, narrow->header.depth, 8);
    const auto* narrowChannel = findComposite(*narrow, 0);
    REQUIRE(ctx, narrowChannel != nullptr && narrowChannel->decoded());
    checkBytes(ctx, narrowChannel->data->bytes,
               bytesOf({0, 0, 1, 1, 1, 2, 2, 3, 255}), "16->8 composite");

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
    auto reduced = writeThenRead(ctx, floats, options);
    REQUIRE(ctx, reduced.has_value());
    const auto* eightBit = findComposite(*reduced, 0);
    REQUIRE(ctx, eightBit != nullptr && eightBit->decoded());
    checkBytes(ctx, eightBit->data->bytes,
               bytesOf({0, 255, 128, 64, 0, 255, 0, 255, 0}), "32->8");

    options.depth = 16;
    auto deeper = writeThenRead(ctx, floats, options);
    REQUIRE(ctx, deeper.has_value());
    const auto* sixteenBit = findComposite(*deeper, 0);
    REQUIRE(ctx, sixteenBit != nullptr && sixteenBit->decoded());
    checkBytes(ctx, sixteenBit->data->bytes,
               be16({0, 65535, 32768, 16384, 0, 65535, 0, 65535, 0}),
               "32->16");
}

PSD_TEST(writer_depth_conversion_must_be_requested_and_defined) {
    psd::Document eight = document(psd::ColorMode::Grayscale, 1, 8, 1, 1);
    eight.composite = makeComposite(eight.header, 0, {0}, {bytesOf({7})});
    psd::WriteOptions options;
    options.depth = 16;
    expectWriteFailure(ctx, eight, options,
                       psd::ErrorCode::UnsupportedFeature);

    options.sampleConversion = psd::SampleConversion::Rescale;
    options.depth = 32;
    expectWriteFailure(ctx, eight, options,
                       psd::ErrorCode::UnsupportedFeature);

    // Converting a document to 1-bit has no defined rounding.
    psd::Document gray = document(psd::ColorMode::Grayscale, 1, 8, 1, 1);
    gray.composite = makeComposite(gray.header, 0, {0}, {bytesOf({7})});
    options = {};
    options.depth = 1;
    options.sampleConversion = psd::SampleConversion::Rescale;
    expectWriteFailure(ctx, gray, options,
                       psd::ErrorCode::UnsupportedFeature);

    // Indexed documents are 8-bit by definition, so a converted depth is
    // rejected rather than producing a palette document with 16-bit indices.
    psd::Document indexed = document(psd::ColorMode::Indexed, 1, 8, 1, 1);
    indexed.colorModeData = Bytes(768);
    indexed.composite =
        makeComposite(indexed.header, 0, {0}, {bytesOf({0})});
    options = {};
    options.depth = 16;
    options.sampleConversion = psd::SampleConversion::Rescale;
    expectWriteFailure(ctx, indexed, options,
                       psd::ErrorCode::UnsupportedFeature);
}

PSD_TEST(writer_reencodes_zip_fixtures_without_loss) {
    const char* files[] = {"zip8_rgb.psd", "zip16_rgb.psd", "zip32_rgb.psd",
                           "zip8_gray.psd", "zip16_gray.psd"};
    for (const char* file : files) {
        auto input = psdtest::requireDocument(ctx, file);
        REQUIRE(ctx, input.has_value());
        psd::WriteOptions options;
        options.version = input->header.version;
        std::string encoded;
        const auto back = writeThenRead(ctx, *input, options, &encoded);
        if (!back.has_value()) {
            ctx.fail(std::string(file) + ": ZIP re-encode failed", __FILE__,
                     __LINE__);
            continue;
        }
        CHECK_EQ(ctx, back->header.depth, input->header.depth);
        CHECK_EQ(ctx, back->header.colorMode, input->header.colorMode);
        CHECK_EQ(ctx, back->header.channels, input->header.channels);
        CHECK_EQ(ctx, back->composite->compression,
                 input->composite->compression);
        REQUIRE(ctx, back->composite->channels.size() ==
                         input->composite->channels.size());
        for (std::size_t index = 0;
             index < input->composite->channels.size(); ++index) {
            const auto& expected = input->composite->channels[index];
            const auto& actual = back->composite->channels[index];
            CHECK_EQ(ctx, actual.id, expected.id);
            CHECK_EQ(ctx, actual.compression, expected.compression);
            REQUIRE(ctx, actual.decoded());
            checkBytes(ctx, actual.data->bytes, expected.data->bytes,
                       (std::string(file) + " composite").c_str());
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
        collect(input->layers, collect, expectedLayers);
        collect(back->layers, collect, actualLayers);
        REQUIRE(ctx, expectedLayers.size() == actualLayers.size());
        for (std::size_t index = 0; index < expectedLayers.size(); ++index) {
            const auto& expected = expectedLayers[index]->channels;
            const auto& actual = actualLayers[index]->channels;
            REQUIRE(ctx, actual.size() == expected.size());
            for (std::size_t channelIndex = 0;
                 channelIndex < expected.size(); ++channelIndex) {
                CHECK_EQ(ctx, actual[channelIndex].id,
                         expected[channelIndex].id);
                CHECK_EQ(ctx, actual[channelIndex].compression,
                         expected[channelIndex].compression);
                if (expected[channelIndex].decoded()) {
                    REQUIRE(ctx, actual[channelIndex].decoded());
                    checkBytes(ctx, actual[channelIndex].data->bytes,
                               expected[channelIndex].data->bytes,
                               (std::string(file) + " layer channel").c_str());
                }
            }
        }
    }
}

PSD_TEST(writer_converted_depth_rescales_every_channel) {
    auto input = psdtest::requireDocument(ctx, "rgb16_rle.psd");
    REQUIRE(ctx, input.has_value());
    psd::WriteOptions options;
    options.depth = 8;
    options.sampleConversion = psd::SampleConversion::Rescale;
    const auto back = writeThenRead(ctx, *input, options);
    REQUIRE(ctx, back.has_value());
    CHECK_EQ(ctx, back->header.depth, 8);
    REQUIRE(ctx, back->composite != nullptr);
    for (std::size_t index = 0; index < back->composite->channels.size();
         ++index) {
        const auto& source = input->composite->channels[index];
        const auto& converted = back->composite->channels[index];
        CHECK_EQ(ctx, converted.id, source.id);
        REQUIRE(ctx, converted.decoded());
        REQUIRE(ctx, converted.data->bytes.size() ==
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
            CHECK_EQ(ctx, std::to_integer<std::uint8_t>(
                              converted.data->bytes[sample]),
                     expected);
        }
    }
}

PSD_TEST(writer_new_mode_documents_need_valid_channels) {
    psd::WriteOptions options;

    // A CMYK header with fewer than four color planes cannot be written.
    psd::Document cmyk = document(psd::ColorMode::CMYK, 3, 8, 1, 1);
    cmyk.composite = makeComposite(cmyk.header, 0, {0, 1, 2},
                                   {bytesOf({1}), bytesOf({2}), bytesOf({3})});
    expectWriteFailure(ctx, cmyk, options, psd::ErrorCode::InvalidHeader);

    // A multichannel composite channel id must keep its plane index: there is
    // no transparency plane to rename.
    psd::Document multi = document(psd::ColorMode::Multichannel, 2, 8, 1, 1);
    multi.composite = makeComposite(multi.header, 0, {0, -1},
                                    {bytesOf({1}), bytesOf({2})});
    expectWriteFailure(ctx, multi, options, psd::ErrorCode::Malformed);

    // A channel whose samples are not the document depth is not silently
    // reinterpreted.
    psd::Document gray = document(psd::ColorMode::Grayscale, 1, 16, 1, 1);
    auto wrongDepth = makeComposite(gray.header, 0, {0}, {be16({1})});
    wrongDepth->channels[0].data = makeData(1, 1, 8, bytesOf({1}));
    gray.composite = wrongDepth;
    expectWriteFailure(ctx, gray, options, psd::ErrorCode::Malformed);
}
