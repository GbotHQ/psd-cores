// SPDX-License-Identifier: BSD-2-Clause
// Whole-document round-trips: read a fixture, write it, read it back, and
// compare every field and every sample. The comparison helpers take a label and
// push it with INFO, so a failure names the file, layer, channel, or resource.
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"
#include "writer_support.h"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace psdtest;

namespace {

[[nodiscard]] bool sameBytes(const Bytes& left, const Bytes& right) {
    return left == right;
}

[[nodiscard]] bool isInterpretedLayerTag(const std::array<char, 4>& key) {
    const std::string text = psd::fourccToString(key);
    return text == "lyid" || text == "luni" || text == "lsct" ||
           text == "lsdk" || text == "iOpa";
}

[[nodiscard]] bool isRegeneratedGlobalTag(const std::array<char, 4>& key) {
    const std::string text = psd::fourccToString(key);
    return text == "Lr16" || text == "Lr32";
}

void compareUnknownTags(const std::vector<psd::AdditionalInfo>& expected,
                        const std::vector<psd::AdditionalInfo>& actual,
                        bool global, const std::string& label) {
    INFO(label);
    std::vector<bool> used(actual.size(), false);
    std::size_t expectedUnknown = 0;
    for (const auto& tag : expected) {
        const bool interpreted = global ? isRegeneratedGlobalTag(tag.key)
                                        : isInterpretedLayerTag(tag.key);
        if (interpreted) {
            continue;
        }
        ++expectedUnknown;
        bool found = false;
        for (std::size_t index = 0; index < actual.size(); ++index) {
            if (used[index]) {
                continue;
            }
            if (actual[index].key == tag.key &&
                actual[index].signature == tag.signature &&
                sameBytes(actual[index].data, tag.data)) {
                used[index] = true;
                found = true;
                break;
            }
        }
        if (!found) {
            FAIL_CHECK("unknown additional-info block '" +
                       psd::fourccToString(tag.key) + "' was not preserved");
        }
        CHECK(found);
    }
    std::size_t actualUnknown = 0;
    for (std::size_t index = 0; index < actual.size(); ++index) {
        const bool interpreted =
            global ? isRegeneratedGlobalTag(actual[index].key)
                   : isInterpretedLayerTag(actual[index].key);
        if (interpreted) {
            continue;
        }
        ++actualUnknown;
        if (!used[index]) {
            FAIL_CHECK("unexpected unknown additional-info block '" +
                       psd::fourccToString(actual[index].key) + "'");
        }
        CHECK(used[index]);
    }
    CHECK(expectedUnknown == actualUnknown);
}

void compareMask(const std::optional<psd::Mask>& expected,
                 const std::optional<psd::Mask>& actual,
                 const std::string& label) {
    INFO(label);
    CHECK(expected.has_value() == actual.has_value());
    if (expected.has_value() != actual.has_value()) {
        FAIL_CHECK("mask presence differs");
        return;
    }
    if (!expected.has_value()) {
        return;
    }
    const auto& left = *expected;
    const auto& right = *actual;
    CHECK(left.rect == right.rect);
    CHECK((left.defaultColor == right.defaultColor &&
           left.flags == right.flags && left.hasReal == right.hasReal &&
           left.realFlags == right.realFlags &&
           left.realUserBackground == right.realUserBackground &&
           left.realRect == right.realRect));
    CHECK_BYTES_EQ(left.extra, right.extra);
}

void compareChannels(const std::vector<psd::Channel>& expected,
                     const std::vector<psd::Channel>& actual,
                     const std::string& label) {
    INFO(label);
    CHECK(expected.size() == actual.size());
    if (expected.size() != actual.size()) {
        return;
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
        const auto& left = expected[index];
        const auto& right = actual[index];
        const std::string channelLabel =
            label + " channel " + std::to_string(left.id);
        INFO(channelLabel);
        CHECK((left.id == right.id &&
               left.compression == right.compression &&
               left.depth == right.depth));
        CHECK(left.decoded() == right.decoded());
        if (left.decoded() != right.decoded()) {
            FAIL_CHECK("decoded state differs");
            continue;
        }
        if (!left.decoded()) {
            continue;
        }
        CHECK((left.data->width == right.data->width &&
               left.data->height == right.data->height &&
               left.data->depth == right.data->depth));
        CHECK_BYTES_EQ(left.data->bytes, right.data->bytes);
    }
}

void compareGroupSection(const psd::GroupSection& expected,
                         const psd::GroupSection& actual,
                         const std::string& label) {
    INFO(label);
    CHECK((expected.rect == actual.rect &&
           expected.name == actual.name &&
           expected.unicodeName == actual.unicodeName &&
           expected.blendMode == actual.blendMode &&
           expected.opacity == actual.opacity &&
           expected.fillOpacity == actual.fillOpacity &&
           expected.clipping == actual.clipping &&
           expected.flags == actual.flags &&
           expected.serializedIndex == actual.serializedIndex));
    CHECK_BYTES_EQ(expected.blendingRanges, actual.blendingRanges);
    compareMask(expected.mask, actual.mask, label + ": group bounding");
    compareChannels(expected.channels, actual.channels,
                    label + ": group bounding");
    compareUnknownTags(expected.additionalInfo, actual.additionalInfo, false,
                       label + ": group bounding");
}

void compareLayers(const std::vector<psd::Layer>& expected,
                   const std::vector<psd::Layer>& actual,
                   const std::string& label) {
    INFO(label);
    CHECK(expected.size() == actual.size());
    if (expected.size() != actual.size()) {
        return;
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
        const auto& left = expected[index];
        const auto& right = actual[index];
        const std::string layerLabel =
            label + " layer[" + std::to_string(index) + "]";
        INFO(layerLabel);
        CHECK((left.psdId == right.psdId && left.name == right.name &&
               left.unicodeName == right.unicodeName &&
               left.displayName() == right.displayName() &&
               left.rect == right.rect && left.kind == right.kind &&
               left.blendMode == right.blendMode &&
               left.opacity == right.opacity &&
               left.fillOpacity == right.fillOpacity &&
               left.clipping == right.clipping &&
               left.flags == right.flags && left.divider == right.divider &&
               left.serializedIndex == right.serializedIndex));
        CHECK_BYTES_EQ(left.blendingRanges, right.blendingRanges);
        compareMask(left.mask, right.mask, layerLabel);
        compareChannels(left.channels, right.channels, layerLabel);
        compareUnknownTags(left.additionalInfo, right.additionalInfo, false,
                           layerLabel);
        CHECK((left.groupSection.has_value() ==
               right.groupSection.has_value()));
        if (left.groupSection.has_value() !=
            right.groupSection.has_value()) {
            FAIL_CHECK("group section presence differs");
        } else if (left.groupSection.has_value()) {
            compareGroupSection(*left.groupSection, *right.groupSection,
                                layerLabel);
        }
        compareLayers(left.children, right.children, layerLabel);
    }
}

void compareResources(const psd::Document& expected,
                      const psd::Document& actual, const std::string& label) {
    INFO(label);
    CHECK(expected.imageResources.size() == actual.imageResources.size());
    if (expected.imageResources.size() != actual.imageResources.size()) {
        return;
    }
    for (std::size_t index = 0; index < expected.imageResources.size();
         ++index) {
        const auto& left = expected.imageResources[index];
        const auto& right = actual.imageResources[index];
        const std::string resourceLabel =
            label + " resource " + std::to_string(left.id);
        INFO(resourceLabel);
        CHECK((left.id == right.id && left.signature == right.signature &&
               left.name == right.name));
        CHECK_BYTES_EQ(left.data, right.data);
    }
}

void compareComposite(const psd::Document& expected,
                      const psd::Document& actual,
                      const std::string& label) {
    INFO(label);
    CHECK((expected.composite == nullptr) == (actual.composite == nullptr));
    if (expected.composite == nullptr || actual.composite == nullptr) {
        if (expected.composite != actual.composite) {
            FAIL_CHECK("composite presence differs");
        }
        return;
    }
    const auto& left = *expected.composite;
    const auto& right = *actual.composite;
    CHECK((left.compression == right.compression &&
           left.channels.size() == right.channels.size()));
    if (left.compression != right.compression ||
        left.channels.size() != right.channels.size()) {
        FAIL_CHECK("composite metadata differs");
        return;
    }
    for (std::size_t index = 0; index < left.channels.size(); ++index) {
        const auto& expectedChannel = left.channels[index];
        const auto& actualChannel = right.channels[index];
        const std::string channelLabel =
            label + " composite channel " + std::to_string(expectedChannel.id);
        INFO(channelLabel);
        CHECK((expectedChannel.id == actualChannel.id &&
               expectedChannel.compression == actualChannel.compression &&
               expectedChannel.depth == actualChannel.depth));
        CHECK(expectedChannel.decoded() == actualChannel.decoded());
        if (expectedChannel.decoded() != actualChannel.decoded()) {
            FAIL_CHECK("decoded state differs");
            continue;
        }
        if (!expectedChannel.decoded()) {
            continue;
        }
        CHECK((expectedChannel.data->width == actualChannel.data->width &&
               expectedChannel.data->height == actualChannel.data->height &&
               expectedChannel.data->depth == actualChannel.data->depth));
        CHECK_BYTES_EQ(expectedChannel.data->bytes,
                       actualChannel.data->bytes);
    }
}

void compareDocuments(const psd::Document& expected,
                      const psd::Document& actual,
                      const std::string& label) {
    INFO(label);
    CHECK((expected.header.version == actual.header.version &&
           expected.header.channels == actual.header.channels &&
           expected.header.width == actual.header.width &&
           expected.header.height == actual.header.height &&
           expected.header.depth == actual.header.depth &&
           expected.header.colorMode == actual.header.colorMode));
    CHECK_BYTES_EQ(expected.colorModeData, actual.colorModeData);
    CHECK_BYTES_EQ(expected.globalLayerMaskInfo, actual.globalLayerMaskInfo);
    CHECK(expected.mergedTransparency == actual.mergedTransparency);
    CHECK(expected.resolution.has_value() == actual.resolution.has_value());
    if (expected.resolution.has_value() != actual.resolution.has_value()) {
        FAIL_CHECK("resolution presence differs");
    } else if (expected.resolution.has_value()) {
        CHECK((expected.resolution->horizontal ==
                   actual.resolution->horizontal &&
               expected.resolution->vertical == actual.resolution->vertical &&
               expected.resolution->horizontalUnit ==
                   actual.resolution->horizontalUnit &&
               expected.resolution->verticalUnit ==
                   actual.resolution->verticalUnit &&
               expected.resolution->widthUnit == actual.resolution->widthUnit &&
               expected.resolution->heightUnit ==
                   actual.resolution->heightUnit));
    }
    compareResources(expected, actual, label);
    compareUnknownTags(expected.globalAdditionalInfo,
                       actual.globalAdditionalInfo, true, label + " global");
    compareLayers(expected.layers, actual.layers, label);
    compareComposite(expected, actual, label);
}

void checkSignature(const std::string& encoded, std::uint16_t version,
                    const std::string& label) {
    INFO(label);
    if (encoded.size() < 6U) {
        FAIL_CHECK("serialized file is too short");
        return;
    }
    CHECK(encoded.compare(0, 4, "8BPS") == 0);
    const auto storedVersion = static_cast<std::uint16_t>(
        (static_cast<unsigned char>(encoded[4]) << 8U) |
        static_cast<unsigned char>(encoded[5]));
    CHECK(storedVersion == version);
}

#if PSD_CORE_HAS_ZIP
/// The writer emits raw and RLE only. A ZIP document reads with decoded
/// samples, so an adapter can re-encode it by declaring the stored
/// compression it wants; this helper applies that to a whole model.
void markChannelsAsRle(std::vector<psd::Layer>& layers) {
    for (auto& layer : layers) {
        for (auto& channel : layer.channels) {
            channel.compression = 1;
        }
        if (layer.groupSection.has_value()) {
            for (auto& channel : layer.groupSection->channels) {
                channel.compression = 1;
            }
        }
        markChannelsAsRle(layer.children);
    }
}
#endif

} // namespace

TEST_CASE("writer_roundtrips_supported_fixtures", "[unit]") {
    // One generated run per fixture, so a regression names the file. The only
    // PSB fixtures in this list are the two .psb files, so the written version
    // follows the extension. The ZIP fixtures are read-then-re-written at their
    // stored compression, so a build without zlib cannot read them at all and
    // leaves them out (writer_fixture_matrix records that failure).
    std::vector<std::string> fixtures = {
        "gray8_1x1.psd", "gray8_rle.psd", "rgb8_raw.psd", "rgb8_rle.psd",
        "rgb8_rle.psb", "gray16_raw.psb", "rgb16_rle.psd", "rgb16_lr16.psd",
        "rgba8_rle.psd", "resources.psd", "cmyk8_raw.psd", "cmyk8_rle.psd",
        "lab8_rle.psd", "indexed8_rle.psd", "ae_flattened_rgb8_raw.psd",
        "ae_flattened_rgb8_rle.psd", "ae_masked_rgb8_rle.psd"};
#if PSD_CORE_HAS_ZIP
    fixtures.emplace_back("cmyk8_zip.psd");
    fixtures.emplace_back("cmyk16_zip.psd");
#endif
    const std::string name = GENERATE_REF(from_range(fixtures));
    INFO("fixture: " << name);

    const psd::Document input = requireDocument(name);
    const std::uint16_t version = name.ends_with(".psb") ? 2U : 1U;

    psd::WriteOptions options;
    options.version = version;
    options.depth = 0;
    options.preserveUnknown = true;
    options.writeComposite = true;

    std::string encoded;
    const psd::Document output = writeThenRead(input, options, &encoded);
    checkSignature(encoded, version, name);
    compareDocuments(input, output, name + " round-trip");
    if (!output.diagnostics.empty()) {
        FAIL_CHECK(name + " round-trip produced " +
                   std::to_string(output.diagnostics.size()) +
                   " reader diagnostics");
    }
}

TEST_CASE("writer_reencodes_decoded_zip_channels_as_rle", "[unit]") {
#if PSD_CORE_HAS_ZIP
    const std::string name =
        GENERATE(as<std::string>{}, "zip8_rgb.psd", "zip8_gray.psd",
                 "zip16_rgb.psd", "zip16_rgb.psb");
    INFO("fixture: " << name);

    const psd::Document input = requireDocument(name);
    REQUIRE(input.composite != nullptr);

    psd::Document expected = input;
    markChannelsAsRle(expected.layers);
    auto composite = std::make_shared<psd::ImageData>(*expected.composite);
    composite->compression = 1;
    for (auto& channel : composite->channels) {
        channel.compression = 1;
    }
    expected.composite = composite;

    psd::WriteOptions options;
    options.version = expected.header.version;
    options.depth = 0;
    options.preserveUnknown = true;
    options.writeComposite = true;
    std::string encoded;
    const psd::Document output = writeThenRead(expected, options, &encoded);
    checkSignature(encoded, expected.header.version, name);
    compareDocuments(expected, output, name + " ZIP to RLE");
#else
    // A no-zlib build cannot read a ZIP document at all, so there are no
    // decoded channels to re-encode.
    SUCCEED("no zlib: nothing to re-encode");
#endif
}

TEST_CASE("writer_reencodes_psd_as_psb", "[unit]") {
    const psd::Document input = requireDocument("rgb8_rle.psd");
    psd::WriteOptions options;
    options.version = 2;
    options.depth = 0;
    std::string encoded;
    const psd::Document output = writeThenRead(input, options, &encoded);
    checkSignature(encoded, 2, "psd-to-psb");
    psd::Document expected = input;
    expected.header.version = 2;
    compareDocuments(expected, output, "psd-to-psb");
}

TEST_CASE("writer_reencodes_psb_as_psd", "[unit]") {
    const psd::Document input = requireDocument("rgb8_rle.psb");
    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    std::string encoded;
    const psd::Document output = writeThenRead(input, options, &encoded);
    checkSignature(encoded, 1, "psb-to-psd");
    psd::Document expected = input;
    expected.header.version = 1;
    compareDocuments(expected, output, "psb-to-psd");
}

TEST_CASE("writer_16bit_layout_is_lr16", "[unit]") {
    const std::string name = GENERATE(as<std::string>{}, "rgb16_rle.psd",
                                      "rgb16_lr16.psd", "gray16_raw.psb");
    INFO("fixture: " << name);

    const psd::Document input = requireDocument(name);
    psd::WriteOptions options;
    options.version = input.header.version;
    options.depth = 0;
    std::string encoded;
    const psd::Document output = writeThenRead(input, options, &encoded);
    CHECK(output.header.depth == 16);
    CHECK(encoded.find("Lr16") != std::string::npos);
    CHECK(encoded.find("8BPS") != std::string::npos);
}

namespace {

struct FixtureRow {
    std::string file;
    bool readable;
    bool writable;
    psd::ErrorCode writeCode;
};

std::ostream& operator<<(std::ostream& out, const FixtureRow& row) {
    return out << row.file;
}

/// Every fixture's readability and writability, in one table. The ZIP rows
/// differ between builds, so the table is built at run time.
std::vector<FixtureRow> fixtureRows() {
    return {
        {"gray8_1x1.psd", true, true, psd::ErrorCode::None},
        {"gray8_rle.psd", true, true, psd::ErrorCode::None},
        {"gray16_raw.psb", true, true, psd::ErrorCode::None},
        {"rgb8_raw.psd", true, true, psd::ErrorCode::None},
        {"rgb8_rle.psd", true, true, psd::ErrorCode::None},
        {"rgb8_rle.psb", true, true, psd::ErrorCode::None},
        {"rgb16_rle.psd", true, true, psd::ErrorCode::None},
        {"rgb16_lr16.psd", true, true, psd::ErrorCode::None},
        {"rgba8_rle.psd", true, true, psd::ErrorCode::None},
        {"resources.psd", true, true, psd::ErrorCode::None},
        {"rgb32_raw.psd", true, true, psd::ErrorCode::None},
        {"rgb32_rle.psd", true, true, psd::ErrorCode::None},
#if PSD_CORE_HAS_ZIP
        {"zip_layer.psd", true, true, psd::ErrorCode::None},
        {"zip_composite.psd", true, true, psd::ErrorCode::None},
#else
            // No zlib: these documents fail to read instead of reaching the
            // writer's own ZIP rejection.
        {"zip_layer.psd", false, false, psd::ErrorCode::None},
        {"zip_composite.psd", false, false, psd::ErrorCode::None},
#endif
        {"cmyk8_raw.psd", true, true, psd::ErrorCode::None},
        {"cmyk8_rle.psd", true, true, psd::ErrorCode::None},
#if PSD_CORE_HAS_ZIP
        {"cmyk8_zip.psd", true, true, psd::ErrorCode::None},
        {"cmyk16_zip.psd", true, true, psd::ErrorCode::None},
#else
        {"cmyk8_zip.psd", false, false, psd::ErrorCode::None},
        {"cmyk16_zip.psd", false, false, psd::ErrorCode::None},
#endif
        {"lab8_rle.psd", true, true, psd::ErrorCode::None},
        {"lab32_raw.psd", true, true, psd::ErrorCode::None},
        {"indexed8_rle.psd", true, true, psd::ErrorCode::None},
        {"duotone8_raw.psd", true, true, psd::ErrorCode::None},
        {"multichannel8_raw.psd", true, true, psd::ErrorCode::None},
        {"multichannel16_rle.psd", true, true, psd::ErrorCode::None},
        {"bitmap1_raw.psd", true, true, psd::ErrorCode::None},
        {"bitmap1_rle.psd", true, true, psd::ErrorCode::None},
        // 1-bit ZIP is rejected on its depth before any zlib is needed, so the
        // document reads (undecoded, with a diagnostic) and the write fails for
        // the same reason with or without ZIP support.
        {"bitmap1_zip.psd", true, false, psd::ErrorCode::UnsupportedFeature},
        {"ae_masked_rgb8_rle.psd", true, true, psd::ErrorCode::None},
        {"bad_depth.psd", false, false, psd::ErrorCode::None},
        {"bad_resource_length.psd", false, false, psd::ErrorCode::None},
        {"bad_rle.psd", false, false, psd::ErrorCode::None},
        {"bad_signature.psd", false, false, psd::ErrorCode::None},
        {"bad_version.psd", false, false, psd::ErrorCode::None},
        {"bitmap1_bad_depth.psd", false, false, psd::ErrorCode::None},
        {"indexed8_bad_depth.psd", false, false, psd::ErrorCode::None},
        {"cmyk8_bad_channels.psd", false, false, psd::ErrorCode::None},
        {"unknown_mode.psd", false, false, psd::ErrorCode::None},
        {"huge_dims.psd", false, false, psd::ErrorCode::None},
        {"truncated_composite.psd", false, false, psd::ErrorCode::None},
        {"truncated_header.psd", false, false, psd::ErrorCode::None},
        {"truncated_layers.psd", false, false, psd::ErrorCode::None},
        {"zero_size.psd", false, false, psd::ErrorCode::None},
    };
}

} // namespace

TEST_CASE("writer_fixture_matrix", "[unit]") {
    const FixtureRow& row = GENERATE_REF(from_range(fixtureRows()));
    INFO("fixture: " << row.file << " readable=" << row.readable
                     << " writable=" << row.writable);
    const std::string& file = row.file;
    const bool readable = row.readable;
    const bool writable = row.writable;
    INFO("fixture: " << file
                     << " readable=" << readable << " writable=" << writable);

    auto result = psd::read(psdtest::fixturePath(file));
    CHECK(result.ok() == readable);
    if (!result.ok()) {
        return;
    }
    psd::WriteOptions options;
    options.version = result.value().header.version;
    options.depth = 0;
    std::ostringstream output;
    const auto writeResult = psd::write(result.value(), options, output);
    CHECK(writeResult.ok() == writable);
    if (writable) {
        if (!writeResult.ok()) {
            FAIL_CHECK("write failed: " +
                       std::string(psd::errorCodeName(
                           writeResult.status().code)));
        }
        CHECK(output.str().size() >= 6U);
    } else {
        if (writeResult.ok()) {
            FAIL_CHECK("write unexpectedly succeeded");
        } else if (writeResult.status().code != row.writeCode) {
            FAIL_CHECK("expected " +
                       std::string(psd::errorCodeName(row.writeCode)) +
                       ", got " +
                       std::string(
                           psd::errorCodeName(writeResult.status().code)));
        }
        CHECK(output.str().empty());
    }
}

TEST_CASE("writer_zip_composite_can_be_skipped", "[unit]") {
#if PSD_CORE_HAS_ZIP
    const psd::Document input = requireDocument("zip_composite.psd");
    psd::WriteOptions options;
    options.writeComposite = false;
    const psd::Document output = writeThenRead(input, options);
    CHECK(output.composite == nullptr);
    CHECK(output.diagnostics.count(psd::DiagnosticCode::MissingComposite) >=
          1U);
#else
    // Without zlib the document cannot be read, so there is nothing to skip.
    SUCCEED("no zlib: nothing to skip");
#endif
}

TEST_CASE("writer_roundtrip_without_composite", "[unit]") {
    const psd::Document input = requireDocument("rgb8_rle.psd");
    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    options.writeComposite = false;
    const psd::Document output = writeThenRead(input, options);
    CHECK(output.composite == nullptr);
    psd::Document expected = input;
    expected.composite.reset();
    compareDocuments(expected, output, "rgb8_rle.psd without composite");
}

TEST_CASE("writer_preserves_fixture_unknown_blocks", "[unit]") {
    const psd::Document input = requireDocument("rgb8_rle.psd");
    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    const psd::Document output = writeThenRead(input, options);
    REQUIRE(output.layers.size() == 2U);
    const auto& layer = output.layers[0].children[0].children[0];
    bool sawOdd = false;
    bool sawEven = false;
    for (const auto& tag : layer.additionalInfo) {
        if (psd::fourccToString(tag.key) == "zzzz") {
            sawOdd = true;
            CHECK(tag.data.size() == 3U);
            CHECK(std::to_integer<int>(tag.data[0]) == 0x6F);
        } else if (psd::fourccToString(tag.key) == "zzzy") {
            sawEven = true;
            CHECK(tag.data.size() == 2U);
        }
    }
    CHECK(sawOdd);
    CHECK(sawEven);

    options.preserveUnknown = false;
    psd::Diagnostics diagnostics;
    const psd::Document dropped = writeThenRead(input, options, nullptr,
                                                &diagnostics);
    REQUIRE(dropped.layers.size() == 2U);
    const auto& droppedLayer = dropped.layers[0].children[0].children[0];
    for (const auto& tag : droppedLayer.additionalInfo) {
        const std::string key = psd::fourccToString(tag.key);
        if (key == "zzzz" || key == "zzzy") {
            FAIL_CHECK("unknown layer block survived preserveUnknown=false");
        }
    }
    CHECK(diagnostics.count(psd::DiagnosticCode::PreservationDropped) >= 2U);
}
