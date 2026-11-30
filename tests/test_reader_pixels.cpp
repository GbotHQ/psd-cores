// SPDX-License-Identifier: BSD-2-Clause
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <cstdint>
#include <string>

using psdtest::requireDocument;

namespace {

const psd::Channel* findChannel(const psd::Layer& layer, std::int16_t id) {
    for (const auto& channel : layer.channels) {
        if (channel.id == id) {
            return &channel;
        }
    }
    return nullptr;
}

const psd::Channel* findComposite(const psd::Document& doc, std::int16_t id) {
    if (doc.composite == nullptr) {
        return nullptr;
    }
    return doc.composite->find(id);
}

} // namespace

PSD_TEST(pixels_rgb8_rle_and_mask) {
    auto document = requireDocument(ctx, "rgb8_rle.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;

    REQUIRE(ctx, doc.layers.size() == 2U);
    const auto& layerA = doc.layers[0].children[0].children[0];
    const auto* red = findChannel(layerA, 0);
    const auto* green = findChannel(layerA, 1);
    const auto* blue = findChannel(layerA, 2);
    const auto* mask = findChannel(layerA, -2);
    REQUIRE(ctx, red != nullptr && green != nullptr && blue != nullptr);
    REQUIRE(ctx, mask != nullptr);
    REQUIRE(ctx, red->decoded() && green->decoded() && blue->decoded());
    REQUIRE(ctx, mask->decoded());

    CHECK_EQ(ctx, red->data->sample8(0, 0), 10);
    CHECK_EQ(ctx, green->data->sample8(0, 0), 20);
    CHECK_EQ(ctx, blue->data->sample8(0, 0), 30);
    CHECK_EQ(ctx, red->data->sample8(2, 1), 200);
    CHECK_EQ(ctx, green->data->sample8(2, 1), 100);
    CHECK_EQ(ctx, blue->data->sample8(2, 1), 50);
    CHECK_EQ(ctx, mask->data->width, 3U);
    CHECK_EQ(ctx, mask->data->height, 2U);
    for (std::uint32_t y = 0; y < 2; ++y) {
        for (std::uint32_t x = 0; x < 3; ++x) {
            CHECK_EQ(ctx, mask->data->sample8(x, y), 128);
        }
    }

    const auto& layerB = doc.layers[1];
    const auto* b0 = findChannel(layerB, 0);
    REQUIRE(ctx, b0 != nullptr && b0->decoded());
    CHECK_EQ(ctx, b0->data->sample8(5, 4), (5 * 17 + 4 * 3) % 256);

    const auto* compositeRed = findComposite(doc, 0);
    const auto* compositeGreen = findComposite(doc, 1);
    const auto* compositeBlue = findComposite(doc, 2);
    REQUIRE(ctx,
            compositeRed != nullptr && compositeGreen != nullptr &&
                compositeBlue != nullptr);
    REQUIRE(ctx, compositeRed->decoded() && compositeGreen->decoded() &&
                     compositeBlue->decoded());
    CHECK_EQ(ctx, compositeRed->data->sample8(0, 0), 12);
    CHECK_EQ(ctx, compositeGreen->data->sample8(0, 0), 34);
    CHECK_EQ(ctx, compositeBlue->data->sample8(0, 0), 56);
    CHECK_EQ(ctx, compositeRed->data->sample8(8, 6), 12);
}

PSD_TEST(pixels_rgb8_raw) {
    auto document = requireDocument(ctx, "rgb8_raw.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    CHECK_EQ(ctx, layer.rect.right, 7);
    CHECK_EQ(ctx, layer.rect.bottom, 5);
    const auto* red = findChannel(layer, 0);
    const auto* green = findChannel(layer, 1);
    const auto* blue = findChannel(layer, 2);
    REQUIRE(ctx, red != nullptr && green != nullptr && blue != nullptr);
    CHECK_EQ(ctx, red->compression, 0);
    CHECK_EQ(ctx, red->data->sample8(3, 2), 31);
    CHECK_EQ(ctx, green->data->sample8(3, 2), 42);
    CHECK_EQ(ctx, blue->data->sample8(3, 2), 9);
    CHECK_EQ(ctx, red->data->sample8(6, 4), 61);
    CHECK_EQ(ctx, green->data->sample8(6, 4), 82);
    CHECK_EQ(ctx, blue->data->sample8(6, 4), 27);

    const auto* composite = findComposite(doc, 0);
    REQUIRE(ctx, composite != nullptr && composite->decoded());
    CHECK_EQ(ctx, composite->data->sample8(0, 0), 0);
}

PSD_TEST(pixels_gray8) {
    auto document = requireDocument(ctx, "gray8_rle.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    const auto* gray = findChannel(layer, 0);
    const auto* mask = findChannel(layer, -2);
    REQUIRE(ctx, gray != nullptr && mask != nullptr);
    CHECK_EQ(ctx, gray->data->sample8(0, 0), 0);
    CHECK_EQ(ctx, gray->data->sample8(4, 3), 190);
    CHECK_EQ(ctx, mask->data->width, 2U);
    CHECK_EQ(ctx, mask->data->height, 2U);
    CHECK_EQ(ctx, mask->data->sample8(1, 1), 200);
    CHECK_EQ(ctx, layer.mask->flags, 4);
    CHECK(ctx, layer.mask->inverted());

    const auto* composite = findComposite(doc, 0);
    REQUIRE(ctx, composite != nullptr && composite->decoded());
    CHECK_EQ(ctx, composite->data->sample8(4, 3), 77);
    CHECK_EQ(ctx, doc.header.colorMode,
             static_cast<std::uint16_t>(psd::ColorMode::Grayscale));
}

PSD_TEST(pixels_one_by_one) {
    auto document = requireDocument(ctx, "gray8_1x1.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.header.width, 1U);
    CHECK_EQ(ctx, doc.header.height, 1U);
    CHECK_EQ(ctx, doc.layers.size(), 0U);
    const auto* composite = findComposite(doc, 0);
    REQUIRE(ctx, composite != nullptr && composite->decoded());
    CHECK_EQ(ctx, composite->data->sample8(0, 0), 0x7F);
}

PSD_TEST(pixels_rgb16) {
    auto document = requireDocument(ctx, "rgb16_rle.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    const auto* red = findChannel(layer, 0);
    const auto* green = findChannel(layer, 1);
    const auto* blue = findChannel(layer, 2);
    REQUIRE(ctx, red != nullptr && green != nullptr && blue != nullptr);
    CHECK_EQ(ctx, red->data->sample16(0, 0), 1000);
    CHECK_EQ(ctx, red->data->sample16(4, 0), 1400);
    CHECK_EQ(ctx, green->data->sample16(0, 3), 23000);
    CHECK_EQ(ctx, blue->data->sample16(4, 3), 40007);
    CHECK_EQ(ctx, red->data->depth, 16);

    const auto* compositeRed = findComposite(doc, 0);
    const auto* compositeGreen = findComposite(doc, 1);
    const auto* compositeBlue = findComposite(doc, 2);
    REQUIRE(ctx, compositeRed != nullptr && compositeGreen != nullptr &&
                     compositeBlue != nullptr);
    CHECK_EQ(ctx, compositeRed->data->sample16(0, 0), 1000);
    CHECK_EQ(ctx, compositeGreen->data->sample16(4, 3), 2000);
    CHECK_EQ(ctx, compositeBlue->data->sample16(0, 0), 3000);
}

PSD_TEST(pixels_16bit_lr16) {
    auto document = requireDocument(ctx, "rgb16_lr16.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto* red = findChannel(doc.layers[0], 0);
    REQUIRE(ctx, red != nullptr && red->decoded());
    CHECK_EQ(ctx, red->data->sample16(0, 0), 1000);
    CHECK_EQ(ctx, red->data->sample16(3, 2), 1300);
}

PSD_TEST(pixels_gray16_psb) {
    auto document = requireDocument(ctx, "gray16_raw.psb");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK(ctx, doc.header.isPsb());
    CHECK_EQ(ctx, doc.header.depth, 16);
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto* gray = findChannel(doc.layers[0], 0);
    REQUIRE(ctx, gray != nullptr && gray->decoded());
    CHECK_EQ(ctx, gray->data->sample16(0, 0), 1000);
    CHECK_EQ(ctx, gray->data->sample16(2, 1), 2002);
    CHECK_EQ(ctx, gray->compression, 0);
    const auto* composite = findComposite(doc, 0);
    REQUIRE(ctx, composite != nullptr && composite->decoded());
    CHECK_EQ(ctx, composite->data->sample16(3, 2), 0xBEEF);
}

PSD_TEST(pixels_float32) {
    auto document = requireDocument(ctx, "rgb32_raw.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.header.depth, 32);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto* red = findChannel(doc.layers[0], 0);
    const auto* green = findChannel(doc.layers[0], 1);
    const auto* blue = findChannel(doc.layers[0], 2);
    REQUIRE(ctx, red != nullptr && green != nullptr && blue != nullptr);
    CHECK_EQ(ctx, red->data->depth, 32);
    CHECK_EQ(ctx, red->data->sampleFloat(0, 0), 0.25F);
    CHECK_EQ(ctx, green->data->sampleFloat(0, 0), 0.5F);
    CHECK_EQ(ctx, blue->data->sampleFloat(0, 0), 0.75F);
    CHECK_EQ(ctx, red->data->sampleFloat(2, 1), 1.0F);
    CHECK_EQ(ctx, green->data->sampleFloat(2, 1), 0.0F);
    CHECK_EQ(ctx, blue->data->sampleFloat(2, 1), 0.5F);

    const auto* composite = findComposite(doc, 1);
    REQUIRE(ctx, composite != nullptr && composite->decoded());
    CHECK_EQ(ctx, composite->data->sampleFloat(0, 0), 0.25F);
}

PSD_TEST(pixels_rgba8_rle) {
    auto document = requireDocument(ctx, "rgba8_rle.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.header.channels, 4U);
    CHECK_EQ(ctx, doc.header.colorChannels(), 3U);
    CHECK(ctx, doc.mergedTransparency);
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto* alpha = findChannel(doc.layers[0], -1);
    REQUIRE(ctx, alpha != nullptr && alpha->decoded());
    CHECK_EQ(ctx, alpha->data->sample8(0, 0), 200);
    CHECK_EQ(ctx, alpha->data->sample8(4, 2), 196);
    const auto* compositeAlpha = findComposite(doc, -1);
    REQUIRE(ctx, compositeAlpha != nullptr && compositeAlpha->decoded());
    CHECK_EQ(ctx, compositeAlpha->data->sample8(0, 0), 200);
    CHECK_EQ(ctx, compositeAlpha->data->sample8(4, 2), 200);
}

PSD_TEST(pixels_float32_rle) {
    auto document = requireDocument(ctx, "rgb32_rle.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.header.depth, 32);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto* red = findChannel(doc.layers[0], 0);
    const auto* green = findChannel(doc.layers[0], 1);
    const auto* blue = findChannel(doc.layers[0], 2);
    REQUIRE(ctx, red != nullptr && green != nullptr && blue != nullptr);
    CHECK_EQ(ctx, red->compression, 1);
    CHECK_EQ(ctx, red->data->sampleFloat(1, 0), 0.125F);
    CHECK_EQ(ctx, green->data->sampleFloat(1, 0), 0.375F);
    CHECK_EQ(ctx, blue->data->sampleFloat(1, 0), 0.625F);
    CHECK_EQ(ctx, red->data->sampleFloat(0, 1), 0.875F);
    CHECK_EQ(ctx, green->data->sampleFloat(0, 1), 0.75F);
    CHECK_EQ(ctx, blue->data->sampleFloat(0, 1), 0.5F);
    const auto* composite = findComposite(doc, 1);
    REQUIRE(ctx, composite != nullptr && composite->decoded());
    CHECK_EQ(ctx, composite->data->sampleFloat(0, 0), 0.5F);
}

PSD_TEST(zip_channels_are_explicitly_undecoded) {
    auto document = requireDocument(ctx, "zip_layer.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    REQUIRE(ctx, doc.layers.size() == 2U);
    for (const auto& layer : doc.layers) {
        CHECK(ctx, layer.channels.size() >= 3U);
        for (const auto& channel : layer.channels) {
            CHECK(ctx, !channel.decoded());
            CHECK(ctx, channel.compression == 2 || channel.compression == 3);
        }
    }
    const auto zipDiagnostics = doc.diagnostics.count(
        psd::DiagnosticCode::UnsupportedCompression);
    CHECK(ctx, zipDiagnostics >= 6U);
    CHECK(ctx, doc.composite != nullptr);
    const auto* composite = findComposite(doc, 0);
    REQUIRE(ctx, composite != nullptr && composite->decoded());
    CHECK_EQ(ctx, composite->data->sample8(0, 0), 0);
}

PSD_TEST(zip_composite_is_explicitly_undecoded) {
    auto document = requireDocument(ctx, "zip_composite.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    REQUIRE(ctx, doc.composite != nullptr);
    CHECK_EQ(ctx, doc.composite->compression, 2);
    REQUIRE(ctx, doc.composite->channels.size() == 3U);
    for (const auto& channel : doc.composite->channels) {
        CHECK(ctx, !channel.decoded());
    }
    CHECK(ctx, doc.diagnostics.count(
                   psd::DiagnosticCode::UnsupportedCompression) >= 3U);
}

PSD_TEST(read_options_respected) {
    psd::ReadOptions noChannels;
    noChannels.decodeChannels = false;
    auto document = requireDocument(ctx, "rgb8_rle.psd", noChannels);
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    REQUIRE(ctx, doc.layers.size() == 2U);
    const auto& layerA = doc.layers[0].children[0].children[0];
    REQUIRE(ctx, layerA.channels.size() >= 4U);
    for (const auto& channel : layerA.channels) {
        CHECK(ctx, !channel.decoded());
    }
    CHECK(ctx, doc.composite != nullptr);
    CHECK(ctx, findComposite(doc, 0)->decoded());

    psd::ReadOptions noComposite;
    noComposite.decodeComposite = false;
    auto document2 = requireDocument(ctx, "gray8_rle.psd", noComposite);
    REQUIRE(ctx, document2.has_value());
    CHECK(ctx, document2->composite == nullptr);
    REQUIRE(ctx, document2->layers.size() == 1U);
    const auto* gray = findChannel(document2->layers[0], 0);
    REQUIRE(ctx, gray != nullptr && gray->decoded());
    CHECK_EQ(ctx, document2->diagnostics.count(
                     psd::DiagnosticCode::TrailingBytes),
             0U);

    psd::ReadOptions tight;
    tight.memoryBudget = 64;
    auto failure = psd::read(psdtest::fixturePath("rgb8_rle.psd"), tight);
    CHECK(ctx, !failure.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded),
             static_cast<int>(failure.status().code));

    psd::ReadOptions generous;
    generous.memoryBudget = 1024U * 1024U;
    auto success = psd::read(psdtest::fixturePath("rgb8_rle.psd"), generous);
    CHECK(ctx, success.ok());
}
