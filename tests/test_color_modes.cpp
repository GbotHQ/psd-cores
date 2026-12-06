// SPDX-License-Identifier: BSD-2-Clause
// Color-mode and depth breadth: CMYK, Lab, Indexed, Duotone, Multichannel,
// and 1-bit Bitmap.
// tests/fixtures/mode_sources.txt is written by tools/generate_fixtures.py
// from the source arrays that were handed to the generator and verified
// against psd-tools' independent decode of every stored plane. It records the
// FNV-1a hash of the samples psd-core exposes (native big-endian 8/16-bit or
// binary32 bytes, with 1-bit rows expanded to one 0/1 byte per sample), so a
// passing comparison is a byte-exact check against ground truth, not merely a
// successful parse.
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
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

namespace {

using psdtest::requireDocument;
using psdtest::requireFailure;

using SourceKey = std::tuple<std::string, std::string, int>;

struct SourceSamples {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint16_t depth = 0;
    std::uint64_t hash = 0;
};

using SourceTable = std::map<SourceKey, SourceSamples>;

[[nodiscard]] SourceTable loadModeSources() {
    SourceTable table;
    std::ifstream input(psdtest::fixturePath("mode_sources.txt"));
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
        unsigned depth = 0;
        if (!(fields >> owner >> file >> layer >> channel >> width >> height >>
              depth >> hash)) {
            continue;
        }
        if (layer == "-") {
            layer.clear();
        }
        table[SourceKey{file, layer, channel}] = SourceSamples{
            width, height, static_cast<std::uint16_t>(depth),
            std::stoull(hash, nullptr, 16)};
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
        FAIL_CHECK("no source record for " + describe(file, layer, channel.id));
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
    CHECK(data.depth == found->second.depth);
    CHECK(fnv1a64(data.bytes) == found->second.hash);
    ++checked;
}

void walkLayers(const std::string& file,
                const std::vector<psd::Layer>& layers,
                const SourceTable& table, std::size_t& checked) {
    for (const auto& layer : layers) {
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

[[nodiscard]] const psd::Channel* compositeChannel(const psd::Document& doc,
                                                   std::int16_t id) {
    return doc.composite != nullptr ? doc.composite->find(id) : nullptr;
}

} // namespace

TEST_CASE("color_mode_fixtures_match_source_samples", "[parity]") {
    const SourceTable table = loadModeSources();
    REQUIRE(table.size() >= 60U);
    // One generated run per fixture, so a mismatch names the file. A build
    // without zlib cannot read the ZIP fixtures at all; their read failure is
    // zip_channels_report_unsupported_feature, not a sample comparison.
    std::vector<std::string> fixtures = {
        "cmyk8_raw.psd",        "cmyk8_rle.psd",
        "lab8_rle.psd",         "lab32_raw.psd",
        "indexed8_rle.psd",     "duotone8_raw.psd",
        "multichannel8_raw.psd", "multichannel16_rle.psd",
        "bitmap1_raw.psd",      "bitmap1_rle.psd"};
#if PSD_CORE_HAS_ZIP
    fixtures.emplace_back("cmyk8_zip.psd");
    fixtures.emplace_back("cmyk16_zip.psd");
#endif
    const std::string file = GENERATE_REF(from_range(fixtures));
    INFO("fixture: " << file);
    checkFixtureAgainstSources(file, table);
}

TEST_CASE("cmyk_document_keeps_native_channels", "[unit]") {
    const psd::Document document = requireDocument("cmyk8_rle.psd");
    CHECK(static_cast<int>(document.header.mode()) ==
          static_cast<int>(psd::ColorMode::CMYK));
    CHECK(document.header.colorChannels() == 4);
    CHECK(document.header.channels == 5);
    CHECK(document.mergedTransparency);
    REQUIRE(document.composite != nullptr);
    REQUIRE(document.composite->channels.size() == 5U);
    const std::int16_t expectedIds[5] = {0, 1, 2, 3, -1};
    for (std::size_t index = 0; index < 5U; ++index) {
        CHECK(document.composite->channels[index].id == expectedIds[index]);
        CHECK(document.composite->channels[index].decoded());
    }
    // The samples are the stored CMYK ink values: the reader must not convert
    // them to RGB or apply an ICC profile.
    const auto* cyan = compositeChannel(document, 0);
    REQUIRE((cyan != nullptr && cyan->decoded()));
    CHECK(cyan->data->sample8(0, 0) == ((0 * 67 + 0 * 29 + 10 * 37) & 0xFF));
    CHECK(document.diagnostics.count(
                     psd::DiagnosticCode::UnsupportedColorMode) == 0U);
}

TEST_CASE("lab_32bit_supports_overrange_samples", "[unit]") {
    const psd::Document document = requireDocument("lab32_raw.psd");
    CHECK(static_cast<int>(document.header.mode()) ==
          static_cast<int>(psd::ColorMode::Lab));
    CHECK(document.header.depth == 32);
    REQUIRE(document.composite != nullptr);
    REQUIRE(document.composite->channels.size() == 3U);
    const auto* lightness = compositeChannel(document, 0);
    REQUIRE((lightness != nullptr && lightness->decoded()));
    CHECK(lightness->data->depth == 32);
    // Source values run from -0.5 upwards in eighths, including over-range
    // values; a reader that clamps to [0, 1] would change them.
    // (x * 5 + 10 * 7) % 29 / 8 - 0.5 for x = 0..3 is 1.0, 1.625, 2.25, 2.875.
    CHECK(lightness->data->sampleFloat(0, 0) == 1.0F);
    CHECK(lightness->data->sampleFloat(1, 0) == 1.625F);
    CHECK(lightness->data->sampleFloat(2, 0) == 2.25F);
    CHECK(lightness->data->sampleFloat(3, 0) == 2.875F);
    CHECK(document.diagnostics.count(
                     psd::DiagnosticCode::UnsupportedBitDepth) == 1U);
}

TEST_CASE("indexed_palette_is_typed_and_preserved", "[unit]") {
    const psd::Document document = requireDocument("indexed8_rle.psd");
    CHECK(static_cast<int>(document.header.mode()) ==
          static_cast<int>(psd::ColorMode::Indexed));
    CHECK(document.header.colorChannels() == 1);
    REQUIRE(document.colorModeData.size() == 768U);
    const auto palette = document.indexedColorTable();
    REQUIRE(palette.has_value());
    // The generator stores the table as three 256-byte planes.
    CHECK(palette->entries[0][0] == 0);
    CHECK(palette->entries[0][1] == 0);
    CHECK(palette->entries[0][2] == 255);
    CHECK(palette->entries[1][0] == 1);
    CHECK(palette->entries[1][1] == 3);
    CHECK(palette->entries[1][2] == 254);
    CHECK(palette->entries[200][0] == 200);
    CHECK(palette->entries[200][1] == ((200 * 3) & 0xFF));
    CHECK(palette->entries[200][2] == 55);
    // The pixel plane is a palette index, not a colour.
    const auto* index = compositeChannel(document, 0);
    REQUIRE((index != nullptr && index->decoded()));
    CHECK(index->data->sample8(0, 0) == ((10 * 37) & 0xFF));
}

TEST_CASE("indexed_short_palette_is_diagnosed_not_rejected", "[unit]") {
    const psd::Document document =
        requireDocument("indexed8_short_palette.psd");
    CHECK(document.colorModeData.size() == 12U);
    CHECK(!document.indexedColorTable().has_value());
    CHECK(document.diagnostics.count(
                     psd::DiagnosticCode::InvalidValue) == 1U);
    bool mentionsTable = false;
    for (const auto& item : document.diagnostics.items()) {
        if (item.message.find("768") != std::string::npos) {
            mentionsTable = true;
        }
    }
    CHECK(mentionsTable);
    // The index plane is still decoded.
    const auto* index = compositeChannel(document, 0);
    REQUIRE((index != nullptr && index->decoded()));
    CHECK(index->data->width == 4U);
}

TEST_CASE("duotone_data_is_preserved_verbatim", "[unit]") {
    const psd::Document document = requireDocument("duotone8_raw.psd");
    CHECK(static_cast<int>(document.header.mode()) ==
          static_cast<int>(psd::ColorMode::Duotone));
    CHECK(document.colorModeData.size() == 52U);
    CHECK(static_cast<int>(document.colorModeData[0]) == 0);
    CHECK(static_cast<int>(document.colorModeData[3]) == 1);
    CHECK(static_cast<int>(document.colorModeData[4]) == 1);
    CHECK(static_cast<int>(document.colorModeData[51]) == 48);
    CHECK(document.diagnostics.count(
                     psd::DiagnosticCode::UnsupportedColorMode) == 1U);

    // Garbage in the undocumented tone section must not fail the read or be
    // dropped: the channel still decodes and the bytes survive.
    const psd::Document bad = requireDocument("duotone8_bad_curve.psd");
    REQUIRE(bad.colorModeData.size() == document.colorModeData.size());
    CHECK(static_cast<int>(bad.colorModeData[4]) == 0xFF);
    CHECK(static_cast<int>(bad.colorModeData[5]) == 0x13);
    CHECK(static_cast<int>(bad.colorModeData[6]) == 0x37);
    CHECK(static_cast<int>(bad.colorModeData[7]) == 0x11);
    const auto* gray = compositeChannel(bad, 0);
    REQUIRE((gray != nullptr && gray->decoded()));
    CHECK(gray->data->width == 6U);
}

TEST_CASE("multichannel_has_no_transparency_plane", "[unit]") {
    const psd::Document document = requireDocument("multichannel8_raw.psd");
    CHECK(static_cast<int>(document.header.mode()) ==
          static_cast<int>(psd::ColorMode::Multichannel));
    CHECK(document.header.channels == 3);
    CHECK(document.header.colorChannels() == 3);
    CHECK(!document.mergedTransparency);
    REQUIRE(document.composite != nullptr);
    REQUIRE(document.composite->channels.size() == 3U);
    // Every plane is a color/spot plane: no plane is renamed to -1.
    for (std::size_t index = 0; index < 3U; ++index) {
        CHECK(document.composite->channels[index].id ==
              static_cast<std::int16_t>(index));
    }
    REQUIRE(document.layers.size() == 1U);
    for (const auto& channel : document.layers[0].channels) {
        CHECK(channel.id >= 0);
    }
    CHECK(document.diagnostics.count(
                     psd::DiagnosticCode::UnsupportedFeature) == 1U);

    const psd::Document deep = requireDocument("multichannel16_rle.psd");
    CHECK(deep.header.channels == 4);
    CHECK(deep.header.colorChannels() == 4);
    CHECK(!deep.mergedTransparency);
    REQUIRE(deep.composite->channels.size() == 4U);
}

TEST_CASE("bitmap_samples_are_expanded_bits", "[unit]") {
    const psd::Document document = requireDocument("bitmap1_raw.psd");
    CHECK(static_cast<int>(document.header.mode()) ==
          static_cast<int>(psd::ColorMode::Bitmap));
    CHECK(document.header.depth == 1);
    CHECK(document.header.channels == 1);
    REQUIRE(document.composite != nullptr);
    const auto* bit = compositeChannel(document, 0);
    REQUIRE((bit != nullptr && bit->decoded()));
    CHECK(bit->data->depth == 1);
    CHECK(bit->data->width == 10U);
    CHECK(bit->data->height == 4U);
    // One byte per sample, holding the stored bit: 0 or 1 and nothing else.
    // The bit is not inverted, so bit 1 is Photoshop's inked (black) value.
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 10; ++x) {
            const std::uint8_t value = bit->data->sample8(x, y);
            CHECK((value == 0U || value == 1U));
            CHECK(value == static_cast<std::uint8_t>((x * 3 + y * 5 + 10) % 2));
        }
    }
    // Rows wider than a byte exercise the padding between rows.
    const psd::Document rle = requireDocument("bitmap1_rle.psd");
    const auto* wide = compositeChannel(rle, 0);
    REQUIRE((wide != nullptr && wide->decoded()));
    CHECK(wide->data->width == 13U);
    CHECK(wide->data->sample8(12, 4) ==
          static_cast<std::uint8_t>((12 * 3 + 4 * 5 + 10) % 2));
    CHECK(document.diagnostics.count(
                     psd::DiagnosticCode::UnsupportedBitDepth) == 1U);
}

TEST_CASE("bitmap_zip_is_diagnosed_without_decoding", "[unit]") {
    const psd::Document document = requireDocument("bitmap1_zip.psd");
    REQUIRE(document.composite != nullptr);
    CHECK(document.composite->compression == 2);
    for (const auto& channel : document.composite->channels) {
        CHECK(!channel.decoded());
    }
    // One diagnostic for the merged plane and one for the layer channel.
    CHECK(document.diagnostics.count(
                     psd::DiagnosticCode::UnsupportedCompression) == 2U);
    REQUIRE(!document.layers.empty());
    for (const auto& channel : document.layers[0].channels) {
        CHECK(channel.compression == 2);
        CHECK(!channel.decoded());
    }
    bool mentionsBitPacking = false;
    for (const auto& item : document.diagnostics.items()) {
        if (item.code == psd::DiagnosticCode::UnsupportedCompression &&
            item.message.find("1-bit") != std::string::npos) {
            mentionsBitPacking = true;
        }
    }
    CHECK(mentionsBitPacking);
}

TEST_CASE("mode_header_rules_name_the_mode_and_depth", "[unit]") {
    auto [file, code, modeOrDepth] =
        GENERATE(table<std::string, int, std::string>({
            {"bitmap1_bad_depth.psd",
             static_cast<int>(psd::ErrorCode::InvalidHeader), "bitmap"},
            {"indexed8_bad_depth.psd",
             static_cast<int>(psd::ErrorCode::InvalidHeader), "indexed"},
            {"multichannel8_bad_depth.psd",
             static_cast<int>(psd::ErrorCode::InvalidHeader), "multichannel"},
            {"cmyk8_bad_channels.psd",
             static_cast<int>(psd::ErrorCode::InvalidHeader), "cmyk"},
            {"unknown_mode.psd",
             static_cast<int>(psd::ErrorCode::UnsupportedFeature),
             "color mode"},
        }));
    INFO("fixture: " << file);
    const psd::Status status = requireFailure(file);
    CHECK(static_cast<int>(status.code) == code);
    CHECK_THAT(status.message, Catch::Matchers::ContainsSubstring(modeOrDepth));
    CHECK(!status.message.empty());
    CHECK(status.offset != 0U);
}
