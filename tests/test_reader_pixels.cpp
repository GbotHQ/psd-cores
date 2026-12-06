// SPDX-License-Identifier: BSD-2-Clause
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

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

/// Every top-level fixture in tests/fixtures. Malformed fixtures are included
/// on purpose: the lazy test skips the ones an eager read rejects, so a fixture
/// that starts reading still gets compared without maintaining a name list.
std::vector<std::string> fixtureNames() {
    std::vector<std::string> names;
    std::error_code error;
    for (std::filesystem::directory_iterator it(psdtest::fixturePath(""),
                                                error),
         end;
         !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error)) {
            continue;
        }
        const std::string extension = it->path().extension().string();
        if (extension != ".psd" && extension != ".psb") {
            continue;
        }
        names.push_back(it->path().filename().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

void checkChannelData(psdtest::Context& ctx, const psd::ChannelData& expected,
                      const psd::ChannelData& actual,
                      const std::string& scope) {
    CHECK_EQ(ctx, actual.width, expected.width);
    CHECK_EQ(ctx, actual.height, expected.height);
    CHECK_EQ(ctx, actual.depth, expected.depth);
    if (actual.bytes.size() != expected.bytes.size()) {
        ctx.fail(scope + ": decoded bytes are " +
                     std::to_string(actual.bytes.size()) + " long, expected " +
                     std::to_string(expected.bytes.size()),
                 __FILE__, __LINE__);
        return;
    }
    CHECK_BYTES_EQ(ctx, std::span<const std::byte>(actual.bytes),
                   std::span<const std::byte>(expected.bytes));
}

/// Compare one channel record and, when the eager read decoded it, the lazy
/// decode result. Returns the number of channels compared.
void compareChannels(psdtest::Context& ctx, const psd::Reader& reader,
                     const std::vector<psd::Channel>& eagerChannels,
                     const std::vector<psd::Channel>& lazyChannels,
                     const std::string& scope, std::size_t& decodedCount,
                     bool composite = false) {
    CHECK_EQ(ctx, lazyChannels.size(), eagerChannels.size());
    const std::size_t count =
        std::min(lazyChannels.size(), eagerChannels.size());
    for (std::size_t index = 0; index < count; ++index) {
        const psd::Channel& eager = eagerChannels[index];
        const psd::Channel& lazy = lazyChannels[index];
        const std::string channelScope =
            scope + " channel[" + std::to_string(index) + "] id " +
            std::to_string(lazy.id);
        CHECK_EQ(ctx, lazy.id, eager.id);
        CHECK_EQ(ctx, lazy.compression, eager.compression);
        CHECK_EQ(ctx, lazy.depth, eager.depth);
        CHECK_EQ(ctx, lazy.dataLength, eager.dataLength);
        CHECK_EQ(ctx, lazy.dataOffset, eager.dataOffset);
        if (eager.decoded()) {
            CHECK_EQ(ctx, lazy.width, eager.data->width);
            CHECK_EQ(ctx, lazy.height, eager.data->height);
            CHECK(ctx, !lazy.decoded());
            auto decoded = composite
                               ? reader.decodeCompositeChannel(lazy.id)
                               : reader.decodeChannel(lazy);
            if (!decoded.ok()) {
                ctx.fail(channelScope + ": lazy decode failed: " +
                             psd::errorCodeName(decoded.status().code) + ": " +
                             decoded.status().message,
                         __FILE__, __LINE__);
                continue;
            }
            checkChannelData(ctx, *eager.data, *decoded.value(), channelScope);
            ++decodedCount;
        } else {
            // The only eager non-decode is an unsupported compression; the
            // lazy entry point must refuse it too instead of returning empty
            // or partial data.
            auto decoded = composite
                               ? reader.decodeCompositeChannel(lazy.id)
                               : reader.decodeChannel(lazy);
            CHECK(ctx, !decoded.ok());
            if (!decoded.ok()) {
                CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::UnsupportedFeature),
                         static_cast<int>(decoded.status().code));
            }
        }
    }
}

void compareLayerTree(psdtest::Context& ctx, const psd::Reader& reader,
                      const std::vector<psd::Layer>& eagerLayers,
                      const std::vector<psd::Layer>& lazyLayers,
                      const std::string& scope, std::size_t& decodedCount) {
    CHECK_EQ(ctx, lazyLayers.size(), eagerLayers.size());
    const std::size_t count = std::min(lazyLayers.size(), eagerLayers.size());
    for (std::size_t index = 0; index < count; ++index) {
        const psd::Layer& eager = eagerLayers[index];
        const psd::Layer& lazy = lazyLayers[index];
        const std::string layerScope =
            scope + " layer[" + std::to_string(index) + "]";
        CHECK_EQ(ctx, lazy.psdId, eager.psdId);
        CHECK_EQ(ctx, lazy.name, eager.name);
        CHECK_EQ(ctx, lazy.unicodeName, eager.unicodeName);
        CHECK(ctx, lazy.kind == eager.kind);
        CHECK_EQ(ctx, lazy.serializedIndex, eager.serializedIndex);
        CHECK(ctx, lazy.divider == eager.divider);
        CHECK(ctx, lazy.rect == eager.rect);
        CHECK_EQ(ctx, lazy.groupSection.has_value(),
                 eager.groupSection.has_value());
        compareChannels(ctx, reader, eager.channels, lazy.channels, layerScope,
                        decodedCount);
        if (eager.groupSection.has_value() && lazy.groupSection.has_value()) {
            CHECK(ctx, lazy.groupSection->rect == eager.groupSection->rect);
            compareChannels(ctx, reader, eager.groupSection->channels,
                            lazy.groupSection->channels,
                            layerScope + " groupSection", decodedCount);
        }
        compareLayerTree(ctx, reader, eager.children, lazy.children, layerScope,
                         decodedCount);
    }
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

PSD_TEST(lazy_read_matches_eager_for_every_valid_fixture) {
    psd::ReadOptions lazyOptions;
    lazyOptions.lazyChannels = true;
    std::size_t files = 0;
    std::size_t channels = 0;
    for (const std::string& name : fixtureNames()) {
        const auto bytes = psdtest::readFixtureBytes(name);
        REQUIRE(ctx, !bytes.empty());
        auto eager = psd::read(std::span<const std::byte>(bytes));
        if (!eager.ok()) {
            // Malformed fixtures keep failing exactly as before; their lazy
            // behaviour is covered by test_fuzz_regressions.cpp.
            continue;
        }
        auto lazy = psd::read(std::span<const std::byte>(bytes), lazyOptions);
        if (!lazy.ok()) {
            ctx.fail(name + ": lazy read failed: " +
                         psd::errorCodeName(lazy.status().code) + ": " +
                         lazy.status().message,
                     __FILE__, __LINE__);
            continue;
        }
        auto reader = psd::Reader::open(std::span<const std::byte>(bytes),
                                        lazyOptions);
        if (!reader.ok()) {
            ctx.fail(name + ": Reader::open failed: " +
                         psd::errorCodeName(reader.status().code) + ": " +
                         reader.status().message,
                     __FILE__, __LINE__);
            continue;
        }
        const psd::Document& eagerDocument = eager.value();
        const psd::Document& lazyDocument = lazy.value();
        compareLayerTree(ctx, reader.value(), eagerDocument.layers,
                         lazyDocument.layers, name, channels);

        const bool eagerComposite = eagerDocument.composite != nullptr;
        CHECK_EQ(ctx, lazyDocument.composite != nullptr, eagerComposite);
        if (eagerComposite && lazyDocument.composite != nullptr) {
            compareChannels(ctx, reader.value(),
                            eagerDocument.composite->channels,
                            lazyDocument.composite->channels,
                            name + " composite", channels, true);
        }
        ++files;
    }
    // Keep the gate honest: a filter that silently matches nothing is a pass.
    // A no-zlib build skips every ZIP fixture (the eager read rejects it), so
    // the floor is lower there.
#if PSD_CORE_HAS_ZIP
    CHECK(ctx, files >= 40U);
#else
    CHECK(ctx, files >= 25U);
#endif
    CHECK(ctx, channels >= 100U);
}

PSD_TEST(lazy_decode_is_charged_per_call) {
    psd::ReadOptions lazyOptions;
    lazyOptions.lazyChannels = true;
    const auto bytes = psdtest::readFixtureBytes("rgb8_rle.psd");
    REQUIRE(ctx, !bytes.empty());
    auto document = psd::read(std::span<const std::byte>(bytes), lazyOptions);
    REQUIRE(ctx, document.ok());
    REQUIRE(ctx, document.value().layers.size() == 2U);
    const auto& layerA = document.value().layers[0].children[0].children[0];
    const auto* red = findChannel(layerA, 0);
    REQUIRE(ctx, red != nullptr && !red->decoded());
    CHECK_EQ(ctx, red->width, 3U);
    CHECK_EQ(ctx, red->height, 2U);
    CHECK(ctx, red->dataOffset != 0U);

    // A plane is width * height bytes at depth 8. One byte short must fail
    // before any allocation, and the exact size must succeed.
    auto tooSmall = psd::decodeChannel(std::span<const std::byte>(bytes), *red,
                                       5);
    REQUIRE(ctx, !tooSmall.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded),
             static_cast<int>(tooSmall.status().code));
    CHECK(ctx, tooSmall.status().message.find("memory budget") !=
                   std::string::npos);
    auto exact = psd::decodeChannel(std::span<const std::byte>(bytes), *red, 6);
    REQUIRE(ctx, exact.ok());
    CHECK_EQ(ctx, exact.value()->bytes.size(), 6U);

    // The budget is per call, not cumulative across calls.
    for (int attempt = 0; attempt < 4; ++attempt) {
        auto again =
            psd::decodeChannel(std::span<const std::byte>(bytes), *red, 6);
        CHECK(ctx, again.ok());
    }

    auto reader = psd::Reader::open(std::span<const std::byte>(bytes),
                                    lazyOptions);
    REQUIRE(ctx, reader.ok());
    const auto& lazyLayerA =
        reader.value().document().layers[0].children[0].children[0];
    // Three pixel channels, one alpha channel, and one mask channel, 6 bytes
    // each.
    auto layerTooSmall = reader.value().decodeLayer(lazyLayerA, 29);
    REQUIRE(ctx, !layerTooSmall.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded),
             static_cast<int>(layerTooSmall.status().code));
    auto layerExact = reader.value().decodeLayer(lazyLayerA, 30);
    REQUIRE(ctx, layerExact.ok());
    CHECK_EQ(ctx, layerExact.value().size(), 5U);

    // The Reader's default budget is the read budget, overridable per call.
    auto tightReader = psd::Reader::open(std::span<const std::byte>(bytes),
                                         [] {
                                             psd::ReadOptions options;
                                             options.lazyChannels = true;
                                             options.memoryBudget = 5;
                                             return options;
                                         }());
    REQUIRE(ctx, tightReader.ok());
    CHECK_EQ(ctx, tightReader.value().memoryBudget(), 5U);
    const auto& tightChannel = findChannel(
        tightReader.value().document().layers[0].children[0].children[0], 0);
    REQUIRE(ctx, tightChannel != nullptr);
    auto defaultFailure = tightReader.value().decodeChannel(*tightChannel);
    REQUIRE(ctx, !defaultFailure.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded),
             static_cast<int>(defaultFailure.status().code));
    auto overrideSuccess =
        tightReader.value().decodeChannel(*tightChannel, 6);
    CHECK(ctx, overrideSuccess.ok());

    // A raw merged-image plane has the same per-plane accounting.
    const auto rawBytes = psdtest::readFixtureBytes("rgb8_raw.psd");
    REQUIRE(ctx, !rawBytes.empty());
    auto rawReader = psd::Reader::open(std::span<const std::byte>(rawBytes),
                                       lazyOptions);
    REQUIRE(ctx, rawReader.ok());
    auto rawTooSmall =
        rawReader.value().decodeCompositeChannel(0, 34);
    REQUIRE(ctx, !rawTooSmall.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded),
             static_cast<int>(rawTooSmall.status().code));
    auto rawExact = rawReader.value().decodeCompositeChannel(0, 35);
    REQUIRE(ctx, rawExact.ok());
    CHECK_EQ(ctx, rawExact.value()->bytes.size(), 35U);
}

PSD_TEST(structure_only_read_then_one_channel_decode) {
    // The pre-existing opt-out still skips pixel decode, and the recorded span
    // makes a single later decode possible without re-reading the document.
    psd::ReadOptions structureOnly;
    structureOnly.decodeChannels = false;
    structureOnly.decodeComposite = false;
    auto document = requireDocument(ctx, "rgb8_rle.psd", structureOnly);
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    REQUIRE(ctx, doc.composite == nullptr);
    const auto& layerA = doc.layers[0].children[0].children[0];
    const auto* red = findChannel(layerA, 0);
    REQUIRE(ctx, red != nullptr && !red->decoded());
    CHECK_EQ(ctx, red->compression, 1);
    CHECK(ctx, red->dataOffset != 0U);
    CHECK_EQ(ctx, red->width, 3U);
    CHECK_EQ(ctx, red->height, 2U);

    const auto bytes = psdtest::readFixtureBytes("rgb8_rle.psd");
    REQUIRE(ctx, !bytes.empty());
    auto decoded = psd::decodeChannel(std::span<const std::byte>(bytes), *red);
    REQUIRE(ctx, decoded.ok());

    auto eager = psd::read(std::span<const std::byte>(bytes));
    REQUIRE(ctx, eager.ok());
    const auto* eagerRed =
        findChannel(eager.value().layers[0].children[0].children[0], 0);
    REQUIRE(ctx, eagerRed != nullptr && eagerRed->decoded());
    checkChannelData(ctx, *eagerRed->data, *decoded.value(), "red");

    // A Reader opened with the same structure-only options still records the
    // spans and can decode a channel without decoding the rest.
    auto reader =
        psd::Reader::open(psdtest::fixturePath("rgb8_rle.psd"), structureOnly);
    REQUIRE(ctx, reader.ok());
    CHECK(ctx, reader.value().document().composite == nullptr);
    const auto& readerLayer =
        reader.value().document().layers[0].children[0].children[0];
    const auto* readerRed = findChannel(readerLayer, 0);
    REQUIRE(ctx, readerRed != nullptr && !readerRed->decoded());
    auto readerDecoded = reader.value().decodeChannel(*readerRed);
    REQUIRE(ctx, readerDecoded.ok());
    checkChannelData(ctx, *eagerRed->data, *readerDecoded.value(),
                     "reader red");
}

PSD_TEST(reader_owns_a_snapshot_and_decoded_data_outlives_it) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("psd-core-lazy-" + std::to_string(
                                std::chrono::steady_clock::now()
                                    .time_since_epoch()
                                    .count()));
    std::error_code error;
    fs::remove_all(directory, error);
    REQUIRE(ctx, fs::create_directories(directory, error) && !error);
    const fs::path path = directory / "snapshot.psd";

    const auto original = psdtest::readFixtureBytes("rgb8_rle.psd");
    const auto replacement = psdtest::readFixtureBytes("rgb8_raw.psd");
    REQUIRE(ctx, !original.empty() && !replacement.empty());
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(ctx, static_cast<bool>(output));
        output.write(reinterpret_cast<const char*>(original.data()),
                     static_cast<std::streamsize>(original.size()));
    }

    auto eager = psd::read(path);
    REQUIRE(ctx, eager.ok());
    const auto* eagerRed =
        findChannel(eager.value().layers[0].children[0].children[0], 0);
    REQUIRE(ctx, eagerRed != nullptr && eagerRed->decoded());

    std::shared_ptr<const psd::ChannelData> survivor;
    {
        auto reader = psd::Reader::open(path);
        REQUIRE(ctx, reader.ok());
        const auto& document = reader.value().document();
        // Reader is lazy even without requesting it.
        REQUIRE(ctx, document.layers.size() == 2U);
        const auto* channel =
            findChannel(document.layers[0].children[0].children[0], 0);
        REQUIRE(ctx, channel != nullptr && !channel->decoded());

        // Replace the backing file after open(). The Reader must keep serving
        // its snapshot, not the new on-disk contents.
        {
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            REQUIRE(ctx, static_cast<bool>(output));
            output.write(reinterpret_cast<const char*>(replacement.data()),
                         static_cast<std::streamsize>(replacement.size()));
        }
        auto decoded = reader.value().decodeChannel(*channel);
        REQUIRE(ctx, decoded.ok());
        checkChannelData(ctx, *eagerRed->data, *decoded.value(),
                         "snapshot channel");
        survivor = decoded.value();
    }
    // The Reader is destroyed here; the returned plane owns its bytes.
    REQUIRE(ctx, survivor != nullptr);
    CHECK_EQ(ctx, survivor->width, 3U);
    CHECK_EQ(ctx, survivor->height, 2U);
    CHECK_EQ(ctx, survivor->sample8(2, 1), 200);

    fs::remove_all(directory, error);
}

PSD_TEST(reader_copies_a_memory_snapshot) {
    auto buffer = psdtest::readFixtureBytes("rgb8_rle.psd");
    REQUIRE(ctx, !buffer.empty());
    auto eager = psd::read(std::span<const std::byte>(buffer));
    REQUIRE(ctx, eager.ok());
    const auto* eagerRed =
        findChannel(eager.value().layers[0].children[0].children[0], 0);
    REQUIRE(ctx, eagerRed != nullptr && eagerRed->decoded());

    auto reader = psd::Reader::open(std::span<const std::byte>(buffer));
    REQUIRE(ctx, reader.ok());
    // The Reader owns its own copy: scribbling over the caller's buffer must
    // not change what a later decode returns.
    std::fill(buffer.begin(), buffer.end(), std::byte{0});
    const auto* channel =
        findChannel(reader.value().document().layers[0].children[0].children[0],
                    0);
    REQUIRE(ctx, channel != nullptr && !channel->decoded());
    auto decoded = reader.value().decodeChannel(*channel);
    REQUIRE(ctx, decoded.ok());
    checkChannelData(ctx, *eagerRed->data, *decoded.value(), "copied snapshot");
}
