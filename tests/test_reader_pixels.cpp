// SPDX-License-Identifier: BSD-2-Clause
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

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

void checkChannelData(const psd::ChannelData& expected,
                      const psd::ChannelData& actual,
                      const std::string& scope) {
    INFO(scope);
    CHECK(actual.width == expected.width);
    CHECK(actual.height == expected.height);
    CHECK(actual.depth == expected.depth);
    if (actual.bytes.size() != expected.bytes.size()) {
        FAIL_CHECK(scope + ": decoded bytes are " +
                     std::to_string(actual.bytes.size()) + " long, expected " +
                     std::to_string(expected.bytes.size()));
        return;
    }
    CHECK_BYTES_EQ(std::span<const std::byte>(actual.bytes),
                   std::span<const std::byte>(expected.bytes));
}

/// Compare one channel record and, when the eager read decoded it, the lazy
/// decode result. Returns the number of channels compared.
void compareChannels(const psd::Reader& reader,
                     const std::vector<psd::Channel>& eagerChannels,
                     const std::vector<psd::Channel>& lazyChannels,
                     const std::string& scope, std::size_t& decodedCount,
                     bool composite = false) {
    INFO(scope);
    CHECK(lazyChannels.size() == eagerChannels.size());
    const std::size_t count =
        std::min(lazyChannels.size(), eagerChannels.size());
    for (std::size_t index = 0; index < count; ++index) {
        const psd::Channel& eager = eagerChannels[index];
        const psd::Channel& lazy = lazyChannels[index];
        const std::string channelScope =
            scope + " channel[" + std::to_string(index) + "] id " +
            std::to_string(lazy.id);
        INFO(channelScope);
        CHECK(lazy.id == eager.id);
        CHECK(lazy.compression == eager.compression);
        CHECK(lazy.depth == eager.depth);
        CHECK(lazy.dataLength == eager.dataLength);
        CHECK(lazy.dataOffset == eager.dataOffset);
        if (eager.decoded()) {
            CHECK(lazy.width == eager.data->width);
            CHECK(lazy.height == eager.data->height);
            CHECK(!lazy.decoded());
            auto decoded = composite
                               ? reader.decodeCompositeChannel(lazy.id)
                               : reader.decodeChannel(lazy);
            if (!decoded.ok()) {
                FAIL_CHECK(channelScope + ": lazy decode failed: " +
                             psd::errorCodeName(decoded.status().code) + ": " +
                             decoded.status().message);
                continue;
            }
            checkChannelData(*eager.data, *decoded.value(), channelScope);
            ++decodedCount;
        } else {
            // The only eager non-decode is an unsupported compression; the
            // lazy entry point must refuse it too instead of returning empty
            // or partial data.
            auto decoded = composite
                               ? reader.decodeCompositeChannel(lazy.id)
                               : reader.decodeChannel(lazy);
            CHECK(!decoded.ok());
            if (!decoded.ok()) {
                CHECK(static_cast<int>(psd::ErrorCode::UnsupportedFeature) ==
                      static_cast<int>(decoded.status().code));
            }
        }
    }
}

void compareLayerTree(const psd::Reader& reader,
                      const std::vector<psd::Layer>& eagerLayers,
                      const std::vector<psd::Layer>& lazyLayers,
                      const std::string& scope, std::size_t& decodedCount) {
    INFO(scope);
    CHECK(lazyLayers.size() == eagerLayers.size());
    const std::size_t count = std::min(lazyLayers.size(), eagerLayers.size());
    for (std::size_t index = 0; index < count; ++index) {
        const psd::Layer& eager = eagerLayers[index];
        const psd::Layer& lazy = lazyLayers[index];
        const std::string layerScope =
            scope + " layer[" + std::to_string(index) + "]";
        INFO(layerScope);
        CHECK(lazy.psdId == eager.psdId);
        CHECK(lazy.name == eager.name);
        CHECK(lazy.unicodeName == eager.unicodeName);
        CHECK(lazy.kind == eager.kind);
        CHECK(lazy.serializedIndex == eager.serializedIndex);
        CHECK(lazy.divider == eager.divider);
        CHECK(lazy.rect == eager.rect);
        CHECK(lazy.groupSection.has_value() == eager.groupSection.has_value());
        compareChannels(reader, eager.channels, lazy.channels, layerScope,
                        decodedCount);
        if (eager.groupSection.has_value() && lazy.groupSection.has_value()) {
            CHECK(lazy.groupSection->rect == eager.groupSection->rect);
            compareChannels(reader, eager.groupSection->channels,
                            lazy.groupSection->channels,
                            layerScope + " groupSection", decodedCount);
        }
        compareLayerTree(reader, eager.children, lazy.children, layerScope,
                         decodedCount);
    }
}

} // namespace

TEST_CASE("pixels_rgb8_rle_and_mask", "[unit]") {
    const psd::Document doc = requireDocument("rgb8_rle.psd");

    REQUIRE(doc.layers.size() == 2U);
    const auto& layerA = doc.layers[0].children[0].children[0];
    const auto* red = findChannel(layerA, 0);
    const auto* green = findChannel(layerA, 1);
    const auto* blue = findChannel(layerA, 2);
    const auto* mask = findChannel(layerA, -2);
    REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
    REQUIRE(mask != nullptr);
    REQUIRE((red->decoded() && green->decoded() && blue->decoded()));
    REQUIRE(mask->decoded());

    CHECK(red->data->sample8(0, 0) == 10);
    CHECK(green->data->sample8(0, 0) == 20);
    CHECK(blue->data->sample8(0, 0) == 30);
    CHECK(red->data->sample8(2, 1) == 200);
    CHECK(green->data->sample8(2, 1) == 100);
    CHECK(blue->data->sample8(2, 1) == 50);
    CHECK(mask->data->width == 3U);
    CHECK(mask->data->height == 2U);
    for (std::uint32_t y = 0; y < 2; ++y) {
        for (std::uint32_t x = 0; x < 3; ++x) {
            CHECK(mask->data->sample8(x, y) == 128);
        }
    }

    const auto& layerB = doc.layers[1];
    const auto* b0 = findChannel(layerB, 0);
    REQUIRE((b0 != nullptr && b0->decoded()));
    CHECK(b0->data->sample8(5, 4) == (5 * 17 + 4 * 3) % 256);

    const auto* compositeRed = findComposite(doc, 0);
    const auto* compositeGreen = findComposite(doc, 1);
    const auto* compositeBlue = findComposite(doc, 2);
    REQUIRE((compositeRed != nullptr && compositeGreen != nullptr &&
                compositeBlue != nullptr));
    REQUIRE((compositeRed->decoded() && compositeGreen->decoded() &&
                     compositeBlue->decoded()));
    CHECK(compositeRed->data->sample8(0, 0) == 12);
    CHECK(compositeGreen->data->sample8(0, 0) == 34);
    CHECK(compositeBlue->data->sample8(0, 0) == 56);
    CHECK(compositeRed->data->sample8(8, 6) == 12);
}

TEST_CASE("pixels_rgb8_raw", "[unit]") {
    const psd::Document doc = requireDocument("rgb8_raw.psd");
    REQUIRE(doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    CHECK(layer.rect.right == 7);
    CHECK(layer.rect.bottom == 5);
    const auto* red = findChannel(layer, 0);
    const auto* green = findChannel(layer, 1);
    const auto* blue = findChannel(layer, 2);
    REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
    CHECK(red->compression == 0);
    CHECK(red->data->sample8(3, 2) == 31);
    CHECK(green->data->sample8(3, 2) == 42);
    CHECK(blue->data->sample8(3, 2) == 9);
    CHECK(red->data->sample8(6, 4) == 61);
    CHECK(green->data->sample8(6, 4) == 82);
    CHECK(blue->data->sample8(6, 4) == 27);

    const auto* composite = findComposite(doc, 0);
    REQUIRE((composite != nullptr && composite->decoded()));
    CHECK(composite->data->sample8(0, 0) == 0);
}

TEST_CASE("pixels_gray8", "[unit]") {
    const psd::Document doc = requireDocument("gray8_rle.psd");
    CHECK(doc.diagnostics.size() == 0U);
    REQUIRE(doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    const auto* gray = findChannel(layer, 0);
    const auto* mask = findChannel(layer, -2);
    REQUIRE((gray != nullptr && mask != nullptr));
    CHECK(gray->data->sample8(0, 0) == 0);
    CHECK(gray->data->sample8(4, 3) == 190);
    CHECK(mask->data->width == 2U);
    CHECK(mask->data->height == 2U);
    CHECK(mask->data->sample8(1, 1) == 200);
    CHECK(layer.mask->flags == 4);
    CHECK(layer.mask->inverted());

    const auto* composite = findComposite(doc, 0);
    REQUIRE((composite != nullptr && composite->decoded()));
    CHECK(composite->data->sample8(4, 3) == 77);
    CHECK(doc.header.colorMode ==
          static_cast<std::uint16_t>(psd::ColorMode::Grayscale));
}

TEST_CASE("pixels_one_by_one", "[unit]") {
    const psd::Document doc = requireDocument("gray8_1x1.psd");
    CHECK(doc.header.width == 1U);
    CHECK(doc.header.height == 1U);
    CHECK(doc.layers.size() == 0U);
    const auto* composite = findComposite(doc, 0);
    REQUIRE((composite != nullptr && composite->decoded()));
    CHECK(composite->data->sample8(0, 0) == 0x7F);
}

TEST_CASE("pixels_rgb16", "[unit]") {
    const psd::Document doc = requireDocument("rgb16_rle.psd");
    CHECK(doc.diagnostics.size() == 0U);
    REQUIRE(doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    const auto* red = findChannel(layer, 0);
    const auto* green = findChannel(layer, 1);
    const auto* blue = findChannel(layer, 2);
    REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
    CHECK(red->data->sample16(0, 0) == 1000);
    CHECK(red->data->sample16(4, 0) == 1400);
    CHECK(green->data->sample16(0, 3) == 23000);
    CHECK(blue->data->sample16(4, 3) == 40007);
    CHECK(red->data->depth == 16);

    const auto* compositeRed = findComposite(doc, 0);
    const auto* compositeGreen = findComposite(doc, 1);
    const auto* compositeBlue = findComposite(doc, 2);
    REQUIRE((compositeRed != nullptr && compositeGreen != nullptr &&
                     compositeBlue != nullptr));
    CHECK(compositeRed->data->sample16(0, 0) == 1000);
    CHECK(compositeGreen->data->sample16(4, 3) == 2000);
    CHECK(compositeBlue->data->sample16(0, 0) == 3000);
}

TEST_CASE("pixels_16bit_lr16", "[unit]") {
    const psd::Document doc = requireDocument("rgb16_lr16.psd");
    REQUIRE(doc.layers.size() == 1U);
    const auto* red = findChannel(doc.layers[0], 0);
    REQUIRE((red != nullptr && red->decoded()));
    CHECK(red->data->sample16(0, 0) == 1000);
    CHECK(red->data->sample16(3, 2) == 1300);
}

TEST_CASE("pixels_gray16_psb", "[unit]") {
    const psd::Document doc = requireDocument("gray16_raw.psb");
    CHECK(doc.header.isPsb());
    CHECK(doc.header.depth == 16);
    CHECK(doc.diagnostics.size() == 0U);
    REQUIRE(doc.layers.size() == 1U);
    const auto* gray = findChannel(doc.layers[0], 0);
    REQUIRE((gray != nullptr && gray->decoded()));
    CHECK(gray->data->sample16(0, 0) == 1000);
    CHECK(gray->data->sample16(2, 1) == 2002);
    CHECK(gray->compression == 0);
    const auto* composite = findComposite(doc, 0);
    REQUIRE((composite != nullptr && composite->decoded()));
    CHECK(composite->data->sample16(3, 2) == 0xBEEF);
}

TEST_CASE("pixels_float32", "[unit]") {
    const psd::Document doc = requireDocument("rgb32_raw.psd");
    CHECK(doc.header.depth == 32);
    REQUIRE(doc.layers.size() == 1U);
    const auto* red = findChannel(doc.layers[0], 0);
    const auto* green = findChannel(doc.layers[0], 1);
    const auto* blue = findChannel(doc.layers[0], 2);
    REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
    CHECK(red->data->depth == 32);
    CHECK(red->data->sampleFloat(0, 0) == 0.25F);
    CHECK(green->data->sampleFloat(0, 0) == 0.5F);
    CHECK(blue->data->sampleFloat(0, 0) == 0.75F);
    CHECK(red->data->sampleFloat(2, 1) == 1.0F);
    CHECK(green->data->sampleFloat(2, 1) == 0.0F);
    CHECK(blue->data->sampleFloat(2, 1) == 0.5F);

    const auto* composite = findComposite(doc, 1);
    REQUIRE((composite != nullptr && composite->decoded()));
    CHECK(composite->data->sampleFloat(0, 0) == 0.25F);
}

TEST_CASE("pixels_rgba8_rle", "[unit]") {
    const psd::Document doc = requireDocument("rgba8_rle.psd");
    CHECK(doc.header.channels == 4U);
    CHECK(doc.header.colorChannels() == 3U);
    CHECK(doc.mergedTransparency);
    CHECK(doc.diagnostics.size() == 0U);
    REQUIRE(doc.layers.size() == 1U);
    const auto* alpha = findChannel(doc.layers[0], -1);
    REQUIRE((alpha != nullptr && alpha->decoded()));
    CHECK(alpha->data->sample8(0, 0) == 200);
    CHECK(alpha->data->sample8(4, 2) == 196);
    const auto* compositeAlpha = findComposite(doc, -1);
    REQUIRE((compositeAlpha != nullptr && compositeAlpha->decoded()));
    CHECK(compositeAlpha->data->sample8(0, 0) == 200);
    CHECK(compositeAlpha->data->sample8(4, 2) == 200);
}

TEST_CASE("pixels_float32_rle", "[unit]") {
    const psd::Document doc = requireDocument("rgb32_rle.psd");
    CHECK(doc.header.depth == 32);
    REQUIRE(doc.layers.size() == 1U);
    const auto* red = findChannel(doc.layers[0], 0);
    const auto* green = findChannel(doc.layers[0], 1);
    const auto* blue = findChannel(doc.layers[0], 2);
    REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
    CHECK(red->compression == 1);
    CHECK(red->data->sampleFloat(1, 0) == 0.125F);
    CHECK(green->data->sampleFloat(1, 0) == 0.375F);
    CHECK(blue->data->sampleFloat(1, 0) == 0.625F);
    CHECK(red->data->sampleFloat(0, 1) == 0.875F);
    CHECK(green->data->sampleFloat(0, 1) == 0.75F);
    CHECK(blue->data->sampleFloat(0, 1) == 0.5F);
    const auto* composite = findComposite(doc, 1);
    REQUIRE((composite != nullptr && composite->decoded()));
    CHECK(composite->data->sampleFloat(0, 0) == 0.5F);
}

TEST_CASE("read_options_respected", "[unit]") {
    psd::ReadOptions noChannels;
    noChannels.decodeChannels = false;
    const psd::Document doc = requireDocument("rgb8_rle.psd", noChannels);
    REQUIRE(doc.layers.size() == 2U);
    const auto& layerA = doc.layers[0].children[0].children[0];
    REQUIRE(layerA.channels.size() >= 4U);
    for (const auto& channel : layerA.channels) {
        CHECK(!channel.decoded());
    }
    CHECK(doc.composite != nullptr);
    CHECK(findComposite(doc, 0)->decoded());

    psd::ReadOptions noComposite;
    noComposite.decodeComposite = false;
    const psd::Document document2 =
        requireDocument("gray8_rle.psd", noComposite);
    CHECK(document2.composite == nullptr);
    REQUIRE(document2.layers.size() == 1U);
    const auto* gray = findChannel(document2.layers[0], 0);
    REQUIRE((gray != nullptr && gray->decoded()));
    CHECK(document2.diagnostics.count(
                     psd::DiagnosticCode::TrailingBytes) == 0U);

    psd::ReadOptions tight;
    tight.memoryBudget = 64;
    auto failure = psd::read(psdtest::fixturePath("rgb8_rle.psd"), tight);
    CHECK(!failure.ok());
    CHECK(static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded) ==
          static_cast<int>(failure.status().code));

    psd::ReadOptions generous;
    generous.memoryBudget = 1024U * 1024U;
    auto success = psd::read(psdtest::fixturePath("rgb8_rle.psd"), generous);
    CHECK(success.ok());
}

TEST_CASE("fixture_corpus_is_complete", "[unit]") {
    // The sweep below generates one run per top-level fixture. A corpus that
    // loses files would shrink the suite without failing anything, so the floor
    // is asserted here: 66 PSD/PSB fixtures are committed today.
    CHECK(psdtest::fixtureNames().size() >= 60U);
}

TEST_CASE("lazy_read_matches_eager_for_every_valid_fixture", "[unit]") {
    // One generated run per top-level fixture, so a regression names the file
    // instead of aborting a 66-fixture sweep. Malformed fixtures stay in the
    // list on purpose: they are skipped when the eager read rejects them, so a
    // fixture that starts reading still gets compared without a name list.
    const std::vector<std::string> names = psdtest::fixtureNames();
    const std::string name = GENERATE_REF(from_range(names));
    INFO("fixture: " << name);

    psd::ReadOptions lazyOptions;
    lazyOptions.lazyChannels = true;
    const auto bytes = psdtest::readFixtureBytes(name);
    REQUIRE(!bytes.empty());
    auto eager = psd::read(std::span<const std::byte>(bytes));
    if (!eager.ok()) {
        // Malformed fixtures keep failing exactly as before; their lazy
        // behaviour is covered by test_fuzz_regressions.cpp.
        return;
    }
    auto lazy = psd::read(std::span<const std::byte>(bytes), lazyOptions);
    REQUIRE(lazy.ok());
    auto reader = psd::Reader::open(std::span<const std::byte>(bytes),
                                    lazyOptions);
    REQUIRE(reader.ok());

    std::size_t channels = 0;
    const psd::Document& eagerDocument = eager.value();
    const psd::Document& lazyDocument = lazy.value();
    compareLayerTree(reader.value(), eagerDocument.layers, lazyDocument.layers,
                     name, channels);

    const bool eagerComposite = eagerDocument.composite != nullptr;
    CHECK((lazyDocument.composite != nullptr) == eagerComposite);
    if (eagerComposite && lazyDocument.composite != nullptr) {
        compareChannels(reader.value(), eagerDocument.composite->channels,
                        lazyDocument.composite->channels, name + " composite",
                        channels, true);
    }
    // No aggregate check here: Catch2 runs this body once per fixture, and the
    // sweep cannot go vacuous because an empty generator throws. A fixture
    // whose channels stay undecoded (bitmap1_zip.psd) still compares the layer
    // tree and the refusal of every channel.
}

TEST_CASE("lazy_decode_is_charged_per_call", "[unit]") {
    psd::ReadOptions lazyOptions;
    lazyOptions.lazyChannels = true;
    const auto bytes = psdtest::readFixtureBytes("rgb8_rle.psd");
    REQUIRE(!bytes.empty());
    auto document = psd::read(std::span<const std::byte>(bytes), lazyOptions);
    REQUIRE(document.ok());
    REQUIRE(document.value().layers.size() == 2U);
    const auto& layerA = document.value().layers[0].children[0].children[0];
    const auto* red = findChannel(layerA, 0);
    REQUIRE((red != nullptr && !red->decoded()));
    CHECK(red->width == 3U);
    CHECK(red->height == 2U);
    CHECK(red->dataOffset != 0U);

    // A plane is width * height bytes at depth 8. One byte short must fail
    // before any allocation, and the exact size must succeed.
    auto tooSmall = psd::decodeChannel(std::span<const std::byte>(bytes), *red,
                                       5);
    REQUIRE(!tooSmall.ok());
    CHECK(static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded) ==
          static_cast<int>(tooSmall.status().code));
    CHECK(tooSmall.status().message.find("memory budget") !=
                   std::string::npos);
    auto exact = psd::decodeChannel(std::span<const std::byte>(bytes), *red, 6);
    REQUIRE(exact.ok());
    CHECK(exact.value()->bytes.size() == 6U);

    // The budget is per call, not cumulative across calls.
    for (int attempt = 0; attempt < 4; ++attempt) {
        auto again =
            psd::decodeChannel(std::span<const std::byte>(bytes), *red, 6);
        CHECK(again.ok());
    }

    auto reader = psd::Reader::open(std::span<const std::byte>(bytes),
                                    lazyOptions);
    REQUIRE(reader.ok());
    const auto& lazyLayerA =
        reader.value().document().layers[0].children[0].children[0];
    // Three pixel channels, one alpha channel, and one mask channel, 6 bytes
    // each.
    auto layerTooSmall = reader.value().decodeLayer(lazyLayerA, 29);
    REQUIRE(!layerTooSmall.ok());
    CHECK(static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded) ==
          static_cast<int>(layerTooSmall.status().code));
    auto layerExact = reader.value().decodeLayer(lazyLayerA, 30);
    REQUIRE(layerExact.ok());
    CHECK(layerExact.value().size() == 5U);

    // The Reader's default budget is the read budget, overridable per call.
    auto tightReader = psd::Reader::open(std::span<const std::byte>(bytes),
                                         [] {
                                             psd::ReadOptions options;
                                             options.lazyChannels = true;
                                             options.memoryBudget = 5;
                                             return options;
                                         }());
    REQUIRE(tightReader.ok());
    CHECK(tightReader.value().memoryBudget() == 5U);
    const auto& tightChannel = findChannel(
        tightReader.value().document().layers[0].children[0].children[0], 0);
    REQUIRE(tightChannel != nullptr);
    auto defaultFailure = tightReader.value().decodeChannel(*tightChannel);
    REQUIRE(!defaultFailure.ok());
    CHECK(static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded) ==
          static_cast<int>(defaultFailure.status().code));
    auto overrideSuccess =
        tightReader.value().decodeChannel(*tightChannel, 6);
    CHECK(overrideSuccess.ok());

    // A raw merged-image plane has the same per-plane accounting.
    const auto rawBytes = psdtest::readFixtureBytes("rgb8_raw.psd");
    REQUIRE(!rawBytes.empty());
    auto rawReader = psd::Reader::open(std::span<const std::byte>(rawBytes),
                                       lazyOptions);
    REQUIRE(rawReader.ok());
    auto rawTooSmall =
        rawReader.value().decodeCompositeChannel(0, 34);
    REQUIRE(!rawTooSmall.ok());
    CHECK(static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded) ==
          static_cast<int>(rawTooSmall.status().code));
    auto rawExact = rawReader.value().decodeCompositeChannel(0, 35);
    REQUIRE(rawExact.ok());
    CHECK(rawExact.value()->bytes.size() == 35U);
}

TEST_CASE("structure_only_read_then_one_channel_decode", "[unit]") {
    // The pre-existing opt-out still skips pixel decode, and the recorded span
    // makes a single later decode possible without re-reading the document.
    psd::ReadOptions structureOnly;
    structureOnly.decodeChannels = false;
    structureOnly.decodeComposite = false;
    const psd::Document doc = requireDocument("rgb8_rle.psd", structureOnly);
    REQUIRE(doc.composite == nullptr);
    const auto& layerA = doc.layers[0].children[0].children[0];
    const auto* red = findChannel(layerA, 0);
    REQUIRE((red != nullptr && !red->decoded()));
    CHECK(red->compression == 1);
    CHECK(red->dataOffset != 0U);
    CHECK(red->width == 3U);
    CHECK(red->height == 2U);

    const auto bytes = psdtest::readFixtureBytes("rgb8_rle.psd");
    REQUIRE(!bytes.empty());
    auto decoded = psd::decodeChannel(std::span<const std::byte>(bytes), *red);
    REQUIRE(decoded.ok());

    auto eager = psd::read(std::span<const std::byte>(bytes));
    REQUIRE(eager.ok());
    const auto* eagerRed =
        findChannel(eager.value().layers[0].children[0].children[0], 0);
    REQUIRE((eagerRed != nullptr && eagerRed->decoded()));
    checkChannelData(*eagerRed->data, *decoded.value(), "red");

    // A Reader opened with the same structure-only options still records the
    // spans and can decode a channel without decoding the rest.
    auto reader =
        psd::Reader::open(psdtest::fixturePath("rgb8_rle.psd"), structureOnly);
    REQUIRE(reader.ok());
    CHECK(reader.value().document().composite == nullptr);
    const auto& readerLayer =
        reader.value().document().layers[0].children[0].children[0];
    const auto* readerRed = findChannel(readerLayer, 0);
    REQUIRE((readerRed != nullptr && !readerRed->decoded()));
    auto readerDecoded = reader.value().decodeChannel(*readerRed);
    REQUIRE(readerDecoded.ok());
    checkChannelData(*eagerRed->data, *readerDecoded.value(),
                     "reader red");
}

TEST_CASE("reader_owns_a_snapshot_and_decoded_data_outlives_it", "[unit]") {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("psd-core-lazy-" + std::to_string(
                                std::chrono::steady_clock::now()
                                    .time_since_epoch()
                                    .count()));
    std::error_code error;
    fs::remove_all(directory, error);
    REQUIRE((fs::create_directories(directory, error) && !error));
    const fs::path path = directory / "snapshot.psd";

    const auto original = psdtest::readFixtureBytes("rgb8_rle.psd");
    const auto replacement = psdtest::readFixtureBytes("rgb8_raw.psd");
    REQUIRE((!original.empty() && !replacement.empty()));
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(static_cast<bool>(output));
        output.write(reinterpret_cast<const char*>(original.data()),
                     static_cast<std::streamsize>(original.size()));
    }

    auto eager = psd::read(path);
    REQUIRE(eager.ok());
    const auto* eagerRed =
        findChannel(eager.value().layers[0].children[0].children[0], 0);
    REQUIRE((eagerRed != nullptr && eagerRed->decoded()));

    std::shared_ptr<const psd::ChannelData> survivor;
    {
        auto reader = psd::Reader::open(path);
        REQUIRE(reader.ok());
        const auto& document = reader.value().document();
        // Reader is lazy even without requesting it.
        REQUIRE(document.layers.size() == 2U);
        const auto* channel =
            findChannel(document.layers[0].children[0].children[0], 0);
        REQUIRE((channel != nullptr && !channel->decoded()));

        // Replace the backing file after open(). The Reader must keep serving
        // its snapshot, not the new on-disk contents.
        {
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            REQUIRE(static_cast<bool>(output));
            output.write(reinterpret_cast<const char*>(replacement.data()),
                         static_cast<std::streamsize>(replacement.size()));
        }
        auto decoded = reader.value().decodeChannel(*channel);
        REQUIRE(decoded.ok());
        checkChannelData(*eagerRed->data, *decoded.value(),
                         "snapshot channel");
        survivor = decoded.value();
    }
    // The Reader is destroyed here; the returned plane owns its bytes.
    REQUIRE(survivor != nullptr);
    CHECK(survivor->width == 3U);
    CHECK(survivor->height == 2U);
    CHECK(survivor->sample8(2, 1) == 200);

    fs::remove_all(directory, error);
}

TEST_CASE("reader_copies_a_memory_snapshot", "[unit]") {
    auto buffer = psdtest::readFixtureBytes("rgb8_rle.psd");
    REQUIRE(!buffer.empty());
    auto eager = psd::read(std::span<const std::byte>(buffer));
    REQUIRE(eager.ok());
    const auto* eagerRed =
        findChannel(eager.value().layers[0].children[0].children[0], 0);
    REQUIRE((eagerRed != nullptr && eagerRed->decoded()));

    auto reader = psd::Reader::open(std::span<const std::byte>(buffer));
    REQUIRE(reader.ok());
    // The Reader owns its own copy: scribbling over the caller's buffer must
    // not change what a later decode returns.
    std::fill(buffer.begin(), buffer.end(), std::byte{0});
    const auto* channel =
        findChannel(reader.value().document().layers[0].children[0].children[0],
                    0);
    REQUIRE((channel != nullptr && !channel->decoded()));
    auto decoded = reader.value().decodeChannel(*channel);
    REQUIRE(decoded.ok());
    checkChannelData(*eagerRed->data, *decoded.value(), "copied snapshot");
}
