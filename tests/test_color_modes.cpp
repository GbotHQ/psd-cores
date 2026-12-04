// SPDX-License-Identifier: BSD-2-Clause
//
// Color-mode and depth breadth: CMYK, Lab, Indexed, Duotone, Multichannel,
// and 1-bit Bitmap.
//
// tests/fixtures/mode_sources.txt is written by tools/generate_fixtures.py
// from the source arrays that were handed to the generator and verified
// against psd-tools' independent decode of every stored plane. It records the
// FNV-1a hash of the samples psd-core exposes (native big-endian 8/16-bit or
// binary32 bytes, with 1-bit rows expanded to one 0/1 byte per sample), so a
// passing comparison is a byte-exact check against ground truth, not merely a
// successful parse.
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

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

void checkChannel(psdtest::Context& ctx, const std::string& file,
                  const std::string& layer, const psd::Channel& channel,
                  const SourceTable& table, std::size_t& checked) {
    const SourceKey key{file, layer, int(channel.id)};
    const auto found = table.find(key);
    if (found == table.end()) {
        ctx.fail("no source record for " + describe(file, layer, channel.id),
                 __FILE__, __LINE__);
        return;
    }
    if (!channel.decoded()) {
        ctx.fail("channel is not decoded: " +
                     describe(file, layer, channel.id),
                 __FILE__, __LINE__);
        return;
    }
    const psd::ChannelData& data = *channel.data;
    CHECK_EQ(ctx, data.width, found->second.width);
    CHECK_EQ(ctx, data.height, found->second.height);
    CHECK_EQ(ctx, data.depth, found->second.depth);
    CHECK_EQ(ctx, fnv1a64(data.bytes), found->second.hash);
    ++checked;
}

void walkLayers(psdtest::Context& ctx, const std::string& file,
                const std::vector<psd::Layer>& layers,
                const SourceTable& table, std::size_t& checked) {
    for (const auto& layer : layers) {
        if (!layer.isGroup()) {
            const std::string name = layer.displayName();
            for (const auto& channel : layer.channels) {
                checkChannel(ctx, file, name, channel, table, checked);
            }
        }
        walkLayers(ctx, file, layer.children, table, checked);
    }
}

void checkFixtureAgainstSources(psdtest::Context& ctx, const std::string& file,
                                const SourceTable& table) {
    const auto document = psdtest::requireDocument(ctx, file);
    REQUIRE(ctx, document.has_value());

    std::size_t checked = 0;
    REQUIRE(ctx, document->composite != nullptr);
    for (const auto& channel : document->composite->channels) {
        checkChannel(ctx, file, "", channel, table, checked);
    }
    walkLayers(ctx, file, document->layers, table, checked);

    std::size_t expected = 0;
    for (const auto& entry : table) {
        if (std::get<0>(entry.first) == file) {
            ++expected;
        }
    }
    if (checked != expected) {
        ctx.fail(file + ": checked " + std::to_string(checked) + " of " +
                     std::to_string(expected) +
                     " recorded channels; a layer or channel is missing",
                 __FILE__, __LINE__);
    }
    CHECK_EQ(ctx, checked, expected);
}

[[nodiscard]] const psd::Channel* compositeChannel(const psd::Document& doc,
                                                   std::int16_t id) {
    return doc.composite != nullptr ? doc.composite->find(id) : nullptr;
}

} // namespace

PSD_TEST(color_mode_fixtures_match_source_samples) {
    const SourceTable table = loadModeSources();
    REQUIRE(ctx, table.size() >= 60U);
    const char* files[] = {
        "cmyk8_raw.psd",        "cmyk8_rle.psd",
        "cmyk8_zip.psd",        "cmyk16_zip.psd",
        "lab8_rle.psd",         "lab32_raw.psd",
        "indexed8_rle.psd",     "duotone8_raw.psd",
        "multichannel8_raw.psd",
        "multichannel16_rle.psd",
        "bitmap1_raw.psd",      "bitmap1_rle.psd",
    };
    for (const char* file : files) {
        checkFixtureAgainstSources(ctx, file, table);
    }
}

PSD_TEST(cmyk_document_keeps_native_channels) {
    auto document = psdtest::requireDocument(ctx, "cmyk8_rle.psd");
    REQUIRE(ctx, document.has_value());
    CHECK_EQ(ctx, static_cast<int>(document->header.mode()),
             static_cast<int>(psd::ColorMode::CMYK));
    CHECK_EQ(ctx, document->header.colorChannels(), 4);
    CHECK_EQ(ctx, document->header.channels, 5);
    CHECK(ctx, document->mergedTransparency);
    REQUIRE(ctx, document->composite != nullptr);
    REQUIRE(ctx, document->composite->channels.size() == 5U);
    const std::int16_t expectedIds[5] = {0, 1, 2, 3, -1};
    for (std::size_t index = 0; index < 5U; ++index) {
        CHECK_EQ(ctx, document->composite->channels[index].id,
                 expectedIds[index]);
        CHECK(ctx, document->composite->channels[index].decoded());
    }
    // The samples are the stored CMYK ink values: the reader must not convert
    // them to RGB or apply an ICC profile.
    const auto* cyan = compositeChannel(*document, 0);
    REQUIRE(ctx, cyan != nullptr && cyan->decoded());
    CHECK_EQ(ctx, cyan->data->sample8(0, 0), (0 * 67 + 0 * 29 + 10 * 37) & 0xFF);
    CHECK_EQ(ctx, document->diagnostics.count(
                     psd::DiagnosticCode::UnsupportedColorMode),
             0U);
}

PSD_TEST(lab_32bit_supports_overrange_samples) {
    auto document = psdtest::requireDocument(ctx, "lab32_raw.psd");
    REQUIRE(ctx, document.has_value());
    CHECK_EQ(ctx, static_cast<int>(document->header.mode()),
             static_cast<int>(psd::ColorMode::Lab));
    CHECK_EQ(ctx, document->header.depth, 32);
    REQUIRE(ctx, document->composite != nullptr);
    REQUIRE(ctx, document->composite->channels.size() == 3U);
    const auto* lightness = compositeChannel(*document, 0);
    REQUIRE(ctx, lightness != nullptr && lightness->decoded());
    CHECK_EQ(ctx, lightness->data->depth, 32);
    // Source values run from -0.5 upwards in eighths, including over-range
    // values; a reader that clamps to [0, 1] would change them.
    // (x * 5 + 10 * 7) % 29 / 8 - 0.5 for x = 0..3 is 1.0, 1.625, 2.25, 2.875.
    CHECK_EQ(ctx, lightness->data->sampleFloat(0, 0), 1.0F);
    CHECK_EQ(ctx, lightness->data->sampleFloat(1, 0), 1.625F);
    CHECK_EQ(ctx, lightness->data->sampleFloat(2, 0), 2.25F);
    CHECK_EQ(ctx, lightness->data->sampleFloat(3, 0), 2.875F);
    CHECK_EQ(ctx, document->diagnostics.count(
                     psd::DiagnosticCode::UnsupportedBitDepth),
             1U);
}

PSD_TEST(indexed_palette_is_typed_and_preserved) {
    auto document = psdtest::requireDocument(ctx, "indexed8_rle.psd");
    REQUIRE(ctx, document.has_value());
    CHECK_EQ(ctx, static_cast<int>(document->header.mode()),
             static_cast<int>(psd::ColorMode::Indexed));
    CHECK_EQ(ctx, document->header.colorChannels(), 1);
    REQUIRE(ctx, document->colorModeData.size() == 768U);
    const auto palette = document->indexedColorTable();
    REQUIRE(ctx, palette.has_value());
    // The generator stores the table as three 256-byte planes.
    CHECK_EQ(ctx, palette->entries[0][0], 0);
    CHECK_EQ(ctx, palette->entries[0][1], 0);
    CHECK_EQ(ctx, palette->entries[0][2], 255);
    CHECK_EQ(ctx, palette->entries[1][0], 1);
    CHECK_EQ(ctx, palette->entries[1][1], 3);
    CHECK_EQ(ctx, palette->entries[1][2], 254);
    CHECK_EQ(ctx, palette->entries[200][0], 200);
    CHECK_EQ(ctx, palette->entries[200][1], (200 * 3) & 0xFF);
    CHECK_EQ(ctx, palette->entries[200][2], 55);
    // The pixel plane is a palette index, not a colour.
    const auto* index = compositeChannel(*document, 0);
    REQUIRE(ctx, index != nullptr && index->decoded());
    CHECK_EQ(ctx, index->data->sample8(0, 0), 10 * 37 & 0xFF);
}

PSD_TEST(indexed_short_palette_is_diagnosed_not_rejected) {
    auto document =
        psdtest::requireDocument(ctx, "indexed8_short_palette.psd");
    REQUIRE(ctx, document.has_value());
    CHECK_EQ(ctx, document->colorModeData.size(), 12U);
    CHECK(ctx, !document->indexedColorTable().has_value());
    CHECK_EQ(ctx, document->diagnostics.count(
                     psd::DiagnosticCode::InvalidValue),
             1U);
    bool mentionsTable = false;
    for (const auto& item : document->diagnostics.items()) {
        if (item.message.find("768") != std::string::npos) {
            mentionsTable = true;
        }
    }
    CHECK(ctx, mentionsTable);
    // The index plane is still decoded.
    const auto* index = compositeChannel(*document, 0);
    REQUIRE(ctx, index != nullptr && index->decoded());
    CHECK_EQ(ctx, index->data->width, 4U);
}

PSD_TEST(duotone_data_is_preserved_verbatim) {
    auto document = psdtest::requireDocument(ctx, "duotone8_raw.psd");
    REQUIRE(ctx, document.has_value());
    CHECK_EQ(ctx, static_cast<int>(document->header.mode()),
             static_cast<int>(psd::ColorMode::Duotone));
    CHECK_EQ(ctx, document->colorModeData.size(), 52U);
    CHECK_EQ(ctx, static_cast<int>(document->colorModeData[0]), 0);
    CHECK_EQ(ctx, static_cast<int>(document->colorModeData[3]), 1);
    CHECK_EQ(ctx, static_cast<int>(document->colorModeData[4]), 1);
    CHECK_EQ(ctx, static_cast<int>(document->colorModeData[51]), 48);
    CHECK_EQ(ctx, document->diagnostics.count(
                     psd::DiagnosticCode::UnsupportedColorMode),
             1U);

    // Garbage in the undocumented tone section must not fail the read or be
    // dropped: the channel still decodes and the bytes survive.
    auto bad = psdtest::requireDocument(ctx, "duotone8_bad_curve.psd");
    REQUIRE(ctx, bad.has_value());
    REQUIRE(ctx, bad->colorModeData.size() == document->colorModeData.size());
    CHECK_EQ(ctx, static_cast<int>(bad->colorModeData[4]), 0xFF);
    CHECK_EQ(ctx, static_cast<int>(bad->colorModeData[5]), 0x13);
    CHECK_EQ(ctx, static_cast<int>(bad->colorModeData[6]), 0x37);
    CHECK_EQ(ctx, static_cast<int>(bad->colorModeData[7]), 0x11);
    const auto* gray = compositeChannel(*bad, 0);
    REQUIRE(ctx, gray != nullptr && gray->decoded());
    CHECK_EQ(ctx, gray->data->width, 6U);
}

PSD_TEST(multichannel_has_no_transparency_plane) {
    auto document = psdtest::requireDocument(ctx, "multichannel8_raw.psd");
    REQUIRE(ctx, document.has_value());
    CHECK_EQ(ctx, static_cast<int>(document->header.mode()),
             static_cast<int>(psd::ColorMode::Multichannel));
    CHECK_EQ(ctx, document->header.channels, 3);
    CHECK_EQ(ctx, document->header.colorChannels(), 3);
    CHECK(ctx, !document->mergedTransparency);
    REQUIRE(ctx, document->composite != nullptr);
    REQUIRE(ctx, document->composite->channels.size() == 3U);
    // Every plane is a color/spot plane: no plane is renamed to -1.
    for (std::size_t index = 0; index < 3U; ++index) {
        CHECK_EQ(ctx, document->composite->channels[index].id,
                 static_cast<std::int16_t>(index));
    }
    REQUIRE(ctx, document->layers.size() == 1U);
    for (const auto& channel : document->layers[0].channels) {
        CHECK(ctx, channel.id >= 0);
    }
    CHECK_EQ(ctx, document->diagnostics.count(
                     psd::DiagnosticCode::UnsupportedFeature),
             1U);

    auto deep = psdtest::requireDocument(ctx, "multichannel16_rle.psd");
    REQUIRE(ctx, deep.has_value());
    CHECK_EQ(ctx, deep->header.channels, 4);
    CHECK_EQ(ctx, deep->header.colorChannels(), 4);
    CHECK(ctx, !deep->mergedTransparency);
    REQUIRE(ctx, deep->composite->channels.size() == 4U);
}

PSD_TEST(bitmap_samples_are_expanded_bits) {
    auto document = psdtest::requireDocument(ctx, "bitmap1_raw.psd");
    REQUIRE(ctx, document.has_value());
    CHECK_EQ(ctx, static_cast<int>(document->header.mode()),
             static_cast<int>(psd::ColorMode::Bitmap));
    CHECK_EQ(ctx, document->header.depth, 1);
    CHECK_EQ(ctx, document->header.channels, 1);
    REQUIRE(ctx, document->composite != nullptr);
    const auto* bit = compositeChannel(*document, 0);
    REQUIRE(ctx, bit != nullptr && bit->decoded());
    CHECK_EQ(ctx, bit->data->depth, 1);
    CHECK_EQ(ctx, bit->data->width, 10U);
    CHECK_EQ(ctx, bit->data->height, 4U);
    // One byte per sample, holding the stored bit: 0 or 1 and nothing else.
    // The bit is not inverted, so bit 1 is Photoshop's inked (black) value.
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 10; ++x) {
            const std::uint8_t value = bit->data->sample8(x, y);
            CHECK(ctx, value == 0U || value == 1U);
            CHECK_EQ(ctx, value,
                     static_cast<std::uint8_t>((x * 3 + y * 5 + 10) % 2));
        }
    }
    // Rows wider than a byte exercise the padding between rows.
    auto rle = psdtest::requireDocument(ctx, "bitmap1_rle.psd");
    REQUIRE(ctx, rle.has_value());
    const auto* wide = compositeChannel(*rle, 0);
    REQUIRE(ctx, wide != nullptr && wide->decoded());
    CHECK_EQ(ctx, wide->data->width, 13U);
    CHECK_EQ(ctx, wide->data->sample8(12, 4),
             static_cast<std::uint8_t>((12 * 3 + 4 * 5 + 10) % 2));
    CHECK_EQ(ctx, document->diagnostics.count(
                     psd::DiagnosticCode::UnsupportedBitDepth),
             1U);
}

PSD_TEST(bitmap_zip_is_diagnosed_without_decoding) {
    auto document = psdtest::requireDocument(ctx, "bitmap1_zip.psd");
    REQUIRE(ctx, document.has_value());
    REQUIRE(ctx, document->composite != nullptr);
    CHECK_EQ(ctx, document->composite->compression, 2);
    for (const auto& channel : document->composite->channels) {
        CHECK(ctx, !channel.decoded());
    }
    // One diagnostic for the merged plane and one for the layer channel.
    CHECK_EQ(ctx, document->diagnostics.count(
                     psd::DiagnosticCode::UnsupportedCompression),
             2U);
    REQUIRE(ctx, !document->layers.empty());
    for (const auto& channel : document->layers[0].channels) {
        CHECK_EQ(ctx, channel.compression, 2);
        CHECK(ctx, !channel.decoded());
    }
    bool mentionsBitPacking = false;
    for (const auto& item : document->diagnostics.items()) {
        if (item.code == psd::DiagnosticCode::UnsupportedCompression &&
            item.message.find("1-bit") != std::string::npos) {
            mentionsBitPacking = true;
        }
    }
    CHECK(ctx, mentionsBitPacking);
}

PSD_TEST(mode_header_rules_name_the_mode_and_depth) {
    struct Case {
        const char* file;
        psd::ErrorCode code;
        const char* modeOrDepth;
    };
    const Case cases[] = {
        {"bitmap1_bad_depth.psd", psd::ErrorCode::InvalidHeader, "bitmap"},
        {"indexed8_bad_depth.psd", psd::ErrorCode::InvalidHeader, "indexed"},
        {"multichannel8_bad_depth.psd", psd::ErrorCode::InvalidHeader,
         "multichannel"},
        {"cmyk8_bad_channels.psd", psd::ErrorCode::InvalidHeader, "cmyk"},
        {"unknown_mode.psd", psd::ErrorCode::UnsupportedFeature, "color mode"},
    };
    for (const auto& testCase : cases) {
        auto status = psdtest::requireFailure(ctx, testCase.file);
        REQUIRE(ctx, status.has_value());
        CHECK_EQ(ctx, static_cast<int>(status->code),
                 static_cast<int>(testCase.code));
        CHECK(ctx, status->message.find(testCase.modeOrDepth) !=
                       std::string::npos);
        CHECK(ctx, !status->message.empty());
        CHECK(ctx, status->offset != 0U);
    }
}
