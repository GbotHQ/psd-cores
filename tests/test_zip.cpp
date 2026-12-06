// SPDX-License-Identifier: BSD-2-Clause
//
// ZIP and ZIP-with-prediction channel decode.
// tests/fixtures/zip_sources.txt records the exact source samples of every
// generated ZIP fixture in PSD's native big-endian sample order. It is written
// by tools/generate_fixtures.py from the arrays that are handed to psd-tools,
// not from a decode, so a passing comparison is a byte-exact check against the
// source image. Dedicated cases below also read individual samples whose row
// deltas wrap at the sample width, which a decoder that widens the prediction
// accumulators would get wrong even though it might still inflate cleanly.
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <span>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using psdtest::requireDocument;

#if PSD_CORE_HAS_ZIP

namespace {

using SourceKey = std::tuple<std::string, std::string, int>;

struct SourceSamples {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t hash = 0;
};

using SourceTable = std::map<SourceKey, SourceSamples>;

[[nodiscard]] SourceTable loadSourceSamples() {
    SourceTable table;
    std::ifstream input(psdtest::fixturePath("zip_sources.txt"));
    std::string line;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') {
            continue;
        }
        std::istringstream fields(line);
        std::string owner;
        std::string file;
        std::string layer;
        std::string hash;
        int channel = 0;
        unsigned width = 0;
        unsigned height = 0;
        if (!(fields >> owner >> file >> layer >> channel >> width >> height >>
              hash)) {
            continue;
        }
        if (layer == "-") {
            layer.clear();
        }
        table[SourceKey{file, layer, channel}] =
            SourceSamples{width, height, std::stoull(hash, nullptr, 16)};
    }
    return table;
}

[[nodiscard]] std::uint64_t fnv1a64(const std::vector<std::byte>& bytes) {
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    for (const auto value : bytes) {
        hash ^= std::to_integer<std::uint8_t>(value);
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

[[nodiscard]] const psd::Layer* findLayer(
    const std::vector<psd::Layer>& layers, const std::string& name) {
    for (const auto& layer : layers) {
        if (layer.displayName() == name) {
            return &layer;
        }
        if (const psd::Layer* nested = findLayer(layer.children, name)) {
            return nested;
        }
    }
    return nullptr;
}

[[nodiscard]] const psd::Channel* findChannel(const psd::Layer& layer,
                                              std::int16_t id) {
    for (const auto& channel : layer.channels) {
        if (channel.id == id) {
            return &channel;
        }
    }
    return nullptr;
}

[[nodiscard]] std::string describe(const std::string& file,
                                   const std::string& layer, int channel) {
    return file + (layer.empty() ? " composite" : " layer " + layer) +
           " channel " + std::to_string(channel);
}

void checkChannel(const std::string& file, const std::string& layer,
                  const psd::Channel& channel, const SourceTable& table,
                  std::size_t& checked) {
    INFO(describe(file, layer, channel.id));
    const SourceKey key{file, layer, int(channel.id)};
    const auto found = table.find(key);
    if (found == table.end()) {
        FAIL_CHECK("no source record for " +
                   describe(file, layer, channel.id));
        return;
    }
    if (!channel.decoded()) {
        FAIL_CHECK("channel is not decoded: " +
                   describe(file, layer, channel.id));
        return;
    }
    const psd::ChannelData& data = *channel.data;
    CHECK(data.width == found->second.width);
    CHECK(data.height == found->second.height);
    CHECK(fnv1a64(data.bytes) == found->second.hash);
    ++checked;
}

void walkLayers(const std::string& file, const std::vector<psd::Layer>& layers,
                const SourceTable& table, std::size_t& checked) {
    for (const auto& layer : layers) {
        // Group channel data is undefined; the group test below covers the
        // zero-area ZIP channels, and the source file records pixel samples.
        if (!layer.isGroup()) {
            const std::string name = layer.displayName();
            for (const auto& channel : layer.channels) {
                checkChannel(file, name, channel, table, checked);
            }
        }
        walkLayers(file, layer.children, table, checked);
    }
}

void checkFixtureAgainstSources(const std::string& file,
                                const SourceTable& table) {
    const psd::Document document = requireDocument(file);

    std::size_t checked = 0;
    REQUIRE(document.composite != nullptr);
    for (const auto& channel : document.composite->channels) {
        checkChannel(file, "", channel, table, checked);
    }
    walkLayers(file, document.layers, table, checked);

    std::size_t expected = 0;
    for (const auto& entry : table) {
        if (std::get<0>(entry.first) == file) {
            ++expected;
        }
    }
    if (checked != expected) {
        FAIL_CHECK(file + ": checked " + std::to_string(checked) + " of " +
                   std::to_string(expected) +
                   " recorded channels; a layer or channel is missing");
    }
    CHECK(checked == expected);
}

} // namespace

TEST_CASE("zip_fixtures_match_source_samples", "[parity]") {
    // One generated run per fixture, so a mismatch names the file.
    const SourceTable table = loadSourceSamples();
    REQUIRE(table.size() >= 60U);
    const std::string file = GENERATE(
        as<std::string>{}, "zip8_rgb.psd", "zip8_gray.psd", "zip16_rgb.psd",
        "zip16_rgb.psb", "zip16_gray.psd", "zip32_rgb.psd", "zip32_rgb.psb",
        "zip8_group.psd", "zip_composite_per_plane.psd",
        "zip_composite_per_plane_pred.psd");
    INFO("fixture: " << file);
    checkFixtureAgainstSources(file, table);
}

TEST_CASE("zip_fixture_compressions", "[unit]") {
    auto [file, composite, firstLayer, predictedLayer] =
        GENERATE(table<std::string, int, int, int>({
            {"zip8_rgb.psd", 2, 2, 3},
            {"zip8_gray.psd", 3, 2, 3},
            {"zip16_rgb.psd", 3, 2, 3},
            {"zip16_rgb.psb", 3, 2, 3},
            {"zip16_gray.psd", 2, 2, 3},
            {"zip32_rgb.psd", 3, 2, 3},
            {"zip32_rgb.psb", 2, 2, 3},
        }));
    INFO("fixture: " << file);
    const psd::Document document = requireDocument(file);
    REQUIRE(document.composite != nullptr);
    CHECK(document.composite->compression == composite);
    const psd::Layer* zipped = findLayer(document.layers, "Zip");
    const psd::Layer* predicted = findLayer(document.layers, "ZipPred");
    REQUIRE(zipped != nullptr);
    REQUIRE(predicted != nullptr);
    for (const auto& channel : zipped->channels) {
        CHECK(channel.compression == firstLayer);
        CHECK(channel.decoded());
    }
    for (const auto& channel : predicted->channels) {
        if (channel.id == -2 || channel.id == -3) {
            // A mask channel carries its own writer-selected compression
            // (the 8-bit fixture's ZIP mask is checked separately).
            continue;
        }
        CHECK(channel.compression == predictedLayer);
        CHECK(channel.decoded());
    }
}

TEST_CASE("zip_composite_is_decoded", "[unit]") {
    // The 0.1.0 corpus fixture: a 4 x 3 RGB document whose merged image is a
    // single zlib stream of solid (11, 22, 33) pixels.
    const psd::Document document = requireDocument("zip_composite.psd");
    REQUIRE(document.composite != nullptr);
    CHECK(document.composite->compression == 2);
    REQUIRE(document.composite->channels.size() == 3U);
    const auto* red = document.composite->find(0);
    const auto* green = document.composite->find(1);
    const auto* blue = document.composite->find(2);
    REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
    REQUIRE((red->decoded() && green->decoded() && blue->decoded()));
    for (std::uint32_t y = 0; y < 3; ++y) {
        for (std::uint32_t x = 0; x < 4; ++x) {
            CHECK(red->data->sample8(x, y) == 11);
            CHECK(green->data->sample8(x, y) == 22);
            CHECK(blue->data->sample8(x, y) == 33);
        }
    }
    CHECK(document.diagnostics.count(
              psd::DiagnosticCode::UnsupportedCompression) == 0U);
}

TEST_CASE("zip_layer_fixture_is_decoded", "[unit]") {
    // zip_layer.psd predates this slice: one ZIP and one ZIP-with-prediction
    // layer, both flat 40/0/0 RGB. The prediction layer's channels are
    // compression 3 at depth 8, the case that decodes as a per-byte delta.
    const psd::Document document = requireDocument("zip_layer.psd");
    REQUIRE(document.layers.size() == 2U);
    for (const auto& layer : document.layers) {
        const auto* red = findChannel(layer, 0);
        const auto* green = findChannel(layer, 1);
        const auto* blue = findChannel(layer, 2);
        REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
        REQUIRE((red->decoded() && green->decoded() && blue->decoded()));
        for (std::uint32_t y = 0; y < 3; ++y) {
            for (std::uint32_t x = 0; x < 4; ++x) {
                CHECK(red->data->sample8(x, y) == 40);
                CHECK(green->data->sample8(x, y) == 0);
                CHECK(blue->data->sample8(x, y) == 0);
            }
        }
    }
    CHECK(document.diagnostics.count(
              psd::DiagnosticCode::UnsupportedCompression) == 0U);
}

TEST_CASE("zip_prediction_wraps_at_sample_width", "[unit]") {
    // zip16_rgb.psd layer "ZipPred" red plane is
    // ((x * 30001 + y * 1103 + seed * 7919) % 65536) with seed 4, so the row
    // delta wraps between x = 1 and x = 2.
    const psd::Document document16 = requireDocument("zip16_rgb.psd");
    const psd::Layer* predicted16 = findLayer(document16.layers, "ZipPred");
    REQUIRE(predicted16 != nullptr);
    const psd::Channel* red16 = findChannel(*predicted16, 0);
    REQUIRE((red16 != nullptr && red16->decoded()));
    CHECK(red16->data->sample16(0, 0) == 31676);
    CHECK(red16->data->sample16(1, 0) == 61677);
    CHECK(red16->data->sample16(2, 0) == 26142);
    CHECK(red16->data->sample16(3, 0) == 56143);
    CHECK(red16->data->sample16(0, 1) == 32779);

    // The 8-bit predicted layer wraps at 256.
    const psd::Document document8 = requireDocument("zip8_rgb.psd");
    const psd::Layer* predicted8 = findLayer(document8.layers, "ZipPred");
    REQUIRE(predicted8 != nullptr);
    const psd::Channel* red8 = findChannel(*predicted8, 0);
    REQUIRE((red8 != nullptr && red8->decoded()));
    CHECK(red8->data->sample8(0, 0) == 212);
    CHECK(red8->data->sample8(1, 0) == 53);
    CHECK(red8->data->sample8(2, 0) == 150);
    CHECK(red8->data->sample8(3, 0) == 247);

    // 32-bit prediction sums the row's bytes across four de-interleaved byte
    // planes; the recovered samples are exact binary32 values.
    const psd::Document document32 = requireDocument("zip32_rgb.psd");
    const psd::Layer* predicted32 = findLayer(document32.layers, "ZipPred");
    REQUIRE(predicted32 != nullptr);
    const psd::Channel* red32 = findChannel(*predicted32, 0);
    REQUIRE((red32 != nullptr && red32->decoded()));
    CHECK(red32->data->sampleFloat(0, 0) == 0.34375F);
    CHECK(red32->data->sampleFloat(1, 0) == 0.5F);
    CHECK(red32->data->sampleFloat(2, 0) == 0.65625F);
    CHECK(red32->data->sampleFloat(3, 0) == 0.8125F);
}

TEST_CASE("zip_group_records_without_samples_are_tolerated", "[unit]") {
    // Photoshop stores the document's layer compression in group records even
    // though a group has no channel data. The empty payload must decode to a
    // zero-sized channel, not fail the read or demand a zlib stream.
    const psd::Document document = requireDocument("zip8_group.psd");
    REQUIRE(document.layers.size() == 1U);
    const psd::Layer& group = document.layers[0];
    REQUIRE(group.isGroup());
    CHECK(group.divider == psd::SectionDivider::OpenFolder);
    REQUIRE(!group.channels.empty());
    for (const auto& channel : group.channels) {
        CHECK(channel.compression == 3);
        REQUIRE(channel.decoded());
        CHECK(channel.data->bytes.empty());
        CHECK(channel.data->width == 0U);
        CHECK(channel.data->height == 0U);
    }
    REQUIRE(group.groupSection.has_value());
    for (const auto& channel : group.groupSection->channels) {
        CHECK(channel.compression == 3);
        REQUIRE(channel.decoded());
        CHECK(channel.data->bytes.empty());
    }
    const psd::Layer* layer = findLayer(document.layers, "Zip");
    REQUIRE(layer != nullptr);
    const psd::Channel* red = findChannel(*layer, 0);
    REQUIRE((red != nullptr && red->decoded()));
    CHECK(red->data->sample8(0, 0) == 159);
    CHECK(red->data->sample8(1, 0) == 0);
}

TEST_CASE("zip_layer_mask_is_decoded", "[unit]") {
    const psd::Document document = requireDocument("zip8_rgb.psd");
    const psd::Layer* layer = findLayer(document.layers, "ZipPred");
    REQUIRE(layer != nullptr);
    REQUIRE(layer->mask.has_value());
    CHECK(layer->mask->rect.width() == 3);
    CHECK(layer->mask->rect.height() == 2);
    const psd::Channel* mask = findChannel(*layer, -2);
    REQUIRE(mask != nullptr);
    CHECK(mask->compression == 2);
    REQUIRE(mask->decoded());
    CHECK(mask->data->width == 3U);
    CHECK(mask->data->height == 2U);
    const std::uint8_t expected[2][3] = {{0, 96, 192}, {255, 128, 64}};
    for (std::uint32_t y = 0; y < 2; ++y) {
        for (std::uint32_t x = 0; x < 3; ++x) {
            CHECK(mask->data->sample8(x, y) == expected[y][x]);
        }
    }
}

TEST_CASE("zip_composite_per_plane_framing", "[unit]") {
    // The merged section here stores one zlib stream per plane instead of one
    // stream for every plane. Both framings must decode identically.
    const psd::Document document =
        requireDocument("zip_composite_per_plane.psd");
    REQUIRE(document.composite != nullptr);
    CHECK(document.composite->compression == 2);
    const auto* red = document.composite->find(0);
    const auto* green = document.composite->find(1);
    const auto* blue = document.composite->find(2);
    REQUIRE((red != nullptr && green != nullptr && blue != nullptr));
    REQUIRE((red->decoded() && green->decoded() && blue->decoded()));
    CHECK(red->data->sample8(0, 0) == 108);
    CHECK(green->data->sample8(0, 0) == 161);
    CHECK(blue->data->sample8(0, 0) == 214);
    CHECK(red->data->sample8(4, 2) == (4 * 97 + 2 * 31 + 60 * 53) % 256);

    const psd::Document predicted =
        requireDocument("zip_composite_per_plane_pred.psd");
    REQUIRE(predicted.composite != nullptr);
    CHECK(predicted.composite->compression == 3);
    const auto* predRed = predicted.composite->find(0);
    REQUIRE((predRed != nullptr && predRed->decoded()));
    CHECK(predRed->data->sample16(0, 0) == 16388);
    CHECK(predRed->data->sample16(1, 0) == 46389);
    CHECK(predRed->data->sample16(2, 0) == 10854);
}

TEST_CASE("zip_corrupt_streams_fail_with_diagnostics", "[unit]") {
    auto [file, code, messagePart] =
        GENERATE(table<std::string, int, std::string>({
            {"bad_zip_layer_stream.psd",
             static_cast<int>(psd::ErrorCode::Malformed), "channel ZIP data"},
            {"short_zip_layer.psd",
             static_cast<int>(psd::ErrorCode::Truncated), "channel ZIP data"},
            {"oversized_zip_layer.psd",
             static_cast<int>(psd::ErrorCode::Malformed), "declared"},
            {"truncated_zip_composite.psd",
             static_cast<int>(psd::ErrorCode::Truncated),
             "merged composite ZIP"},
            {"corrupt_zip_composite.psd",
             static_cast<int>(psd::ErrorCode::Malformed),
             "merged composite ZIP"},
            {"oversized_zip_composite.psd",
             static_cast<int>(psd::ErrorCode::Malformed), "declared"},
        }));
    INFO("fixture: " << file);
    const psd::Status status = psdtest::requireFailure(file);
    CHECK(static_cast<int>(status.code) == code);
    CHECK_THAT(status.message, Catch::Matchers::ContainsSubstring(messagePart));
    CHECK(status.offset != 0U);
}

TEST_CASE("zip_truncation_never_returns_partial_channels", "[unit]") {
    const auto full = psdtest::readFixtureBytes("zip_composite.psd");
    REQUIRE(!full.empty());
    const std::size_t keep = GENERATE(std::size_t{140}, std::size_t{145},
                                      std::size_t{148});
    INFO("keep: " << keep << " bytes");
    const auto result = psd::read(
        std::span<const std::byte>(full.data(), std::min(keep, full.size())));
    REQUIRE(!result.ok());
    CHECK((result.status().code == psd::ErrorCode::Truncated ||
           result.status().code == psd::ErrorCode::Malformed));
}

TEST_CASE("zip_trailing_bytes_are_reported", "[unit]") {
    auto bytes = psdtest::readFixtureBytes("zip_composite.psd");
    REQUIRE(!bytes.empty());
    bytes.insert(bytes.end(), 3, std::byte{0});
    auto result = psd::read(std::span<const std::byte>(bytes));
    REQUIRE(result.ok());
    const auto& document = result.value();
    REQUIRE(document.composite != nullptr);
    const auto* red = document.composite->find(0);
    REQUIRE((red != nullptr && red->decoded()));
    CHECK(red->data->sample8(0, 0) == 11);
    CHECK(document.diagnostics.count(psd::DiagnosticCode::TrailingBytes) >=
          1U);
}

TEST_CASE("zip_respects_decode_options_and_budget", "[unit]") {
    psd::ReadOptions noChannels;
    noChannels.decodeChannels = false;
    const psd::Document document = requireDocument("zip16_rgb.psd", noChannels);
    REQUIRE(document.composite != nullptr);
    const psd::Channel* compositeRed = document.composite->find(0);
    REQUIRE(compositeRed != nullptr);
    CHECK(compositeRed->decoded());
    const psd::Layer* layer = findLayer(document.layers, "Zip");
    REQUIRE(layer != nullptr);
    for (const auto& channel : layer->channels) {
        CHECK(!channel.decoded());
    }

    psd::ReadOptions noComposite;
    noComposite.decodeComposite = false;
    const psd::Document document2 =
        requireDocument("zip16_rgb.psd", noComposite);
    CHECK(document2.composite == nullptr);
    const psd::Layer* layer2 = findLayer(document2.layers, "Zip");
    REQUIRE(layer2 != nullptr);
    const psd::Channel* decoded = findChannel(*layer2, 0);
    REQUIRE(decoded != nullptr);
    CHECK(decoded->decoded());

    psd::ReadOptions tight;
    tight.memoryBudget = 256;
    auto failure = psd::read(psdtest::fixturePath("zip16_rgb.psd"), tight);
    CHECK(!failure.ok());
    CHECK(static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded) ==
          static_cast<int>(failure.status().code));
}

#else // !PSD_CORE_HAS_ZIP

TEST_CASE("zip_channels_report_unsupported_feature", "[unit]") {
    // A build without zlib must not silently return undecoded channels for a
    // ZIP-compressed document: the read fails and the message names the
    // configure option that would enable ZIP decoding.
    const std::string file = GENERATE(
        as<std::string>{}, "zip8_rgb.psd", "zip8_gray.psd", "zip16_rgb.psd",
        "zip16_rgb.psb", "zip16_gray.psd", "zip32_rgb.psd", "zip32_rgb.psb",
        "zip8_group.psd", "zip_layer.psd", "zip_composite.psd",
        "zip_composite_per_plane.psd", "zip_composite_per_plane_pred.psd");
    INFO("fixture: " << file);
    const psd::Status status = psdtest::requireFailure(file);
    CHECK(static_cast<int>(psd::ErrorCode::UnsupportedFeature) ==
          static_cast<int>(status.code));
    CHECK_THAT(status.message,
               Catch::Matchers::ContainsSubstring("PSD_CORE_ENABLE_ZIP"));
}

TEST_CASE("zip_channels_can_still_be_skipped", "[unit]") {
    // A structure-only read never touches a compressed channel, so a no-zlib
    // build can still expose the layer tree of a ZIP document.
    psd::ReadOptions structureOnly;
    structureOnly.decodeChannels = false;
    structureOnly.decodeComposite = false;
    const psd::Document document =
        psdtest::requireDocument("zip16_rgb.psd", structureOnly);
    CHECK(document.layers.size() >= 2U);
    CHECK(document.composite == nullptr);
    for (const auto& layer : document.layers) {
        for (const auto& channel : layer.channels) {
            CHECK(!channel.decoded());
        }
    }

    // Skipping only the layer channels is not enough: this document's merged
    // composite is ZIP too, and it must fail rather than decode as empty.
    psd::ReadOptions noChannels;
    noChannels.decodeChannels = false;
    auto failure = psd::read(psdtest::fixturePath("zip16_rgb.psd"), noChannels);
    CHECK(!failure.ok());
    CHECK(static_cast<int>(psd::ErrorCode::UnsupportedFeature) ==
          static_cast<int>(failure.status().code));
}

#endif // PSD_CORE_HAS_ZIP
