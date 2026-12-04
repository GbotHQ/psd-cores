// SPDX-License-Identifier: BSD-2-Clause
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;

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

void fail(psdtest::Context& ctx, const std::string& message) {
    ctx.fail(message, __FILE__, __LINE__);
}

void checkBytes(psdtest::Context& ctx, const Bytes& expected, const Bytes& actual,
                const std::string& label) {
    CHECK(ctx, sameBytes(expected, actual));
    if (!sameBytes(expected, actual)) {
        fail(ctx, label + ": expected " + std::to_string(expected.size()) +
                      " bytes, got " + std::to_string(actual.size()));
    }
}

void compareUnknownTags(psdtest::Context& ctx,
                        const std::vector<psd::AdditionalInfo>& expected,
                        const std::vector<psd::AdditionalInfo>& actual,
                        bool global, const std::string& label) {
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
            fail(ctx, label + ": unknown additional-info block '" +
                          psd::fourccToString(tag.key) +
                          "' was not preserved");
        }
        CHECK(ctx, found);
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
            fail(ctx, label + ": unexpected unknown additional-info block '" +
                          psd::fourccToString(actual[index].key) + "'");
        }
        CHECK(ctx, used[index]);
    }
    if (expectedUnknown != actualUnknown) {
        fail(ctx, label + ": expected " + std::to_string(expectedUnknown) +
                      " unknown blocks, got " +
                      std::to_string(actualUnknown));
    }
}

void compareMask(psdtest::Context& ctx, const std::optional<psd::Mask>& expected,
                 const std::optional<psd::Mask>& actual,
                 const std::string& label) {
    CHECK(ctx, expected.has_value() == actual.has_value());
    if (expected.has_value() != actual.has_value()) {
        fail(ctx, label + ": mask presence differs");
        return;
    }
    if (!expected.has_value()) {
        return;
    }
    const auto& left = *expected;
    const auto& right = *actual;
    CHECK(ctx, left.rect == right.rect);
    if (left.rect != right.rect) {
        fail(ctx, label + ": mask rectangle differs");
    }
    CHECK(ctx, left.defaultColor == right.defaultColor &&
                   left.flags == right.flags &&
                   left.hasReal == right.hasReal &&
                   left.realFlags == right.realFlags &&
                   left.realUserBackground == right.realUserBackground &&
                   left.realRect == right.realRect);
    if (left.defaultColor != right.defaultColor ||
        left.flags != right.flags || left.hasReal != right.hasReal ||
        left.realFlags != right.realFlags ||
        left.realUserBackground != right.realUserBackground ||
        left.realRect != right.realRect) {
        fail(ctx, label + ": mask fields differ");
    }
    checkBytes(ctx, left.extra, right.extra, label + ": mask extra");
}

void compareChannels(psdtest::Context& ctx, const std::vector<psd::Channel>& expected,
                     const std::vector<psd::Channel>& actual,
                     const std::string& label) {
    CHECK_EQ(ctx, expected.size(), actual.size());
    if (expected.size() != actual.size()) {
        fail(ctx, label + ": channel count " +
                      std::to_string(expected.size()) + " vs " +
                      std::to_string(actual.size()));
        return;
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
        const auto& left = expected[index];
        const auto& right = actual[index];
        const std::string channelLabel =
            label + " channel " + std::to_string(left.id);
        CHECK(ctx, left.id == right.id &&
                       left.compression == right.compression &&
                       left.depth == right.depth);
        if (left.id != right.id || left.compression != right.compression ||
            left.depth != right.depth) {
            fail(ctx, channelLabel + ": channel metadata differs");
        }
        CHECK(ctx, left.decoded() == right.decoded());
        if (left.decoded() != right.decoded()) {
            fail(ctx, channelLabel + ": decoded state differs");
            continue;
        }
        if (!left.decoded()) {
            continue;
        }
        CHECK(ctx, left.data->width == right.data->width &&
                       left.data->height == right.data->height &&
                       left.data->depth == right.data->depth);
        if (left.data->width != right.data->width ||
            left.data->height != right.data->height ||
            left.data->depth != right.data->depth) {
            fail(ctx, channelLabel + ": decoded dimensions differ");
        }
        checkBytes(ctx, left.data->bytes, right.data->bytes, channelLabel);
    }
}

void compareGroupSection(psdtest::Context& ctx, const psd::GroupSection& expected,
                         const psd::GroupSection& actual,
                         const std::string& label) {
    CHECK(ctx, expected.rect == actual.rect && expected.name == actual.name &&
                   expected.unicodeName == actual.unicodeName &&
                   expected.blendMode == actual.blendMode &&
                   expected.opacity == actual.opacity &&
                   expected.fillOpacity == actual.fillOpacity &&
                   expected.clipping == actual.clipping &&
                   expected.flags == actual.flags &&
                   expected.serializedIndex == actual.serializedIndex);
    if (expected.rect != actual.rect || expected.name != actual.name ||
        expected.unicodeName != actual.unicodeName ||
        expected.blendMode != actual.blendMode ||
        expected.opacity != actual.opacity ||
        expected.fillOpacity != actual.fillOpacity ||
        expected.clipping != actual.clipping ||
        expected.flags != actual.flags ||
        expected.serializedIndex != actual.serializedIndex) {
        fail(ctx, label + ": group bounding record fields differ");
    }
    checkBytes(ctx, expected.blendingRanges, actual.blendingRanges,
               label + ": group bounding blending ranges");
    compareMask(ctx, expected.mask, actual.mask, label + ": group bounding");
    compareChannels(ctx, expected.channels, actual.channels,
                    label + ": group bounding");
    compareUnknownTags(ctx, expected.additionalInfo, actual.additionalInfo,
                       false, label + ": group bounding");
}

void compareLayers(psdtest::Context& ctx, const std::vector<psd::Layer>& expected,
                   const std::vector<psd::Layer>& actual,
                   const std::string& label) {
    CHECK_EQ(ctx, expected.size(), actual.size());
    if (expected.size() != actual.size()) {
        fail(ctx, label + ": layer count " + std::to_string(expected.size()) +
                      " vs " + std::to_string(actual.size()));
        return;
    }
    for (std::size_t index = 0; index < expected.size(); ++index) {
        const auto& left = expected[index];
        const auto& right = actual[index];
        const std::string layerLabel =
            label + " layer[" + std::to_string(index) + "]";
        CHECK(ctx, left.psdId == right.psdId && left.name == right.name &&
                       left.unicodeName == right.unicodeName &&
                       left.displayName() == right.displayName() &&
                       left.rect == right.rect && left.kind == right.kind &&
                       left.blendMode == right.blendMode &&
                       left.opacity == right.opacity &&
                       left.fillOpacity == right.fillOpacity &&
                       left.clipping == right.clipping &&
                       left.flags == right.flags &&
                       left.divider == right.divider &&
                       left.serializedIndex == right.serializedIndex);
        if (left.psdId != right.psdId || left.name != right.name ||
            left.unicodeName != right.unicodeName ||
            left.displayName() != right.displayName() ||
            left.rect != right.rect || left.kind != right.kind ||
            left.blendMode != right.blendMode ||
            left.opacity != right.opacity ||
            left.fillOpacity != right.fillOpacity ||
            left.clipping != right.clipping || left.flags != right.flags ||
            left.divider != right.divider ||
            left.serializedIndex != right.serializedIndex) {
            fail(ctx, layerLabel + ": layer fields differ");
        }
        checkBytes(ctx, left.blendingRanges, right.blendingRanges,
                   layerLabel + ": blending ranges");
        compareMask(ctx, left.mask, right.mask, layerLabel);
        compareChannels(ctx, left.channels, right.channels, layerLabel);
        compareUnknownTags(ctx, left.additionalInfo, right.additionalInfo,
                           false, layerLabel);
        CHECK(ctx, left.groupSection.has_value() ==
                       right.groupSection.has_value());
        if (left.groupSection.has_value() !=
            right.groupSection.has_value()) {
            fail(ctx, layerLabel + ": group section presence differs");
        } else if (left.groupSection.has_value()) {
            compareGroupSection(ctx, *left.groupSection, *right.groupSection,
                                layerLabel);
        }
        compareLayers(ctx, left.children, right.children, layerLabel);
    }
}

void compareResources(psdtest::Context& ctx, const psd::Document& expected,
                      const psd::Document& actual,
                      const std::string& label) {
    CHECK_EQ(ctx, expected.imageResources.size(),
             actual.imageResources.size());
    if (expected.imageResources.size() != actual.imageResources.size()) {
        fail(ctx, label + ": resource count " +
                      std::to_string(expected.imageResources.size()) + " vs " +
                      std::to_string(actual.imageResources.size()));
        return;
    }
    for (std::size_t index = 0; index < expected.imageResources.size();
         ++index) {
        const auto& left = expected.imageResources[index];
        const auto& right = actual.imageResources[index];
        const std::string resourceLabel =
            label + " resource " + std::to_string(left.id);
        CHECK(ctx, left.id == right.id &&
                       left.signature == right.signature &&
                       left.name == right.name);
        if (left.id != right.id || left.signature != right.signature ||
            left.name != right.name) {
            fail(ctx, resourceLabel + ": resource fields differ");
        }
        checkBytes(ctx, left.data, right.data, resourceLabel);
    }
}

void compareComposite(psdtest::Context& ctx, const psd::Document& expected,
                      const psd::Document& actual,
                      const std::string& label) {
    CHECK(ctx, (expected.composite == nullptr) ==
                   (actual.composite == nullptr));
    if (expected.composite == nullptr || actual.composite == nullptr) {
        if (expected.composite != actual.composite) {
            fail(ctx, label + ": composite presence differs");
        }
        return;
    }
    const auto& left = *expected.composite;
    const auto& right = *actual.composite;
    CHECK(ctx, left.compression == right.compression &&
                   left.channels.size() == right.channels.size());
    if (left.compression != right.compression ||
        left.channels.size() != right.channels.size()) {
        fail(ctx, label + ": composite metadata differs");
        return;
    }
    for (std::size_t index = 0; index < left.channels.size(); ++index) {
        const auto& expectedChannel = left.channels[index];
        const auto& actualChannel = right.channels[index];
        const std::string channelLabel =
            label + " composite channel " + std::to_string(expectedChannel.id);
        CHECK(ctx, expectedChannel.id == actualChannel.id &&
                       expectedChannel.compression ==
                           actualChannel.compression &&
                       expectedChannel.depth == actualChannel.depth);
        if (expectedChannel.id != actualChannel.id ||
            expectedChannel.compression != actualChannel.compression ||
            expectedChannel.depth != actualChannel.depth) {
            fail(ctx, channelLabel + ": metadata differs");
        }
        CHECK(ctx,
              expectedChannel.decoded() == actualChannel.decoded());
        if (expectedChannel.decoded() != actualChannel.decoded()) {
            fail(ctx, channelLabel + ": decoded state differs");
            continue;
        }
        if (!expectedChannel.decoded()) {
            continue;
        }
        CHECK(ctx, expectedChannel.data->width == actualChannel.data->width &&
                       expectedChannel.data->height ==
                           actualChannel.data->height &&
                       expectedChannel.data->depth ==
                           actualChannel.data->depth);
        if (expectedChannel.data->width != actualChannel.data->width ||
            expectedChannel.data->height != actualChannel.data->height ||
            expectedChannel.data->depth != actualChannel.data->depth) {
            fail(ctx, channelLabel + ": dimensions differ");
        }
        checkBytes(ctx, expectedChannel.data->bytes,
                   actualChannel.data->bytes, channelLabel);
    }
}

void compareDocuments(psdtest::Context& ctx, const psd::Document& expected,
                      const psd::Document& actual,
                      const std::string& label) {
    CHECK(ctx, expected.header.version == actual.header.version &&
                   expected.header.channels == actual.header.channels &&
                   expected.header.width == actual.header.width &&
                   expected.header.height == actual.header.height &&
                   expected.header.depth == actual.header.depth &&
                   expected.header.colorMode == actual.header.colorMode);
    if (expected.header.version != actual.header.version ||
        expected.header.channels != actual.header.channels ||
        expected.header.width != actual.header.width ||
        expected.header.height != actual.header.height ||
        expected.header.depth != actual.header.depth ||
        expected.header.colorMode != actual.header.colorMode) {
        fail(ctx, label + ": header differs");
    }
    checkBytes(ctx, expected.colorModeData, actual.colorModeData,
               label + ": color mode data");
    checkBytes(ctx, expected.globalLayerMaskInfo,
               actual.globalLayerMaskInfo, label + ": global layer mask");
    CHECK(ctx, expected.mergedTransparency == actual.mergedTransparency);
    if (expected.mergedTransparency != actual.mergedTransparency) {
        fail(ctx, label + ": merged transparency flag differs");
    }
    CHECK(ctx, expected.resolution.has_value() ==
                   actual.resolution.has_value());
    if (expected.resolution.has_value() != actual.resolution.has_value()) {
        fail(ctx, label + ": resolution presence differs");
    } else if (expected.resolution.has_value()) {
        CHECK(ctx, expected.resolution->horizontal ==
                           actual.resolution->horizontal &&
                       expected.resolution->vertical ==
                           actual.resolution->vertical &&
                       expected.resolution->horizontalUnit ==
                           actual.resolution->horizontalUnit &&
                       expected.resolution->verticalUnit ==
                           actual.resolution->verticalUnit &&
                       expected.resolution->widthUnit ==
                           actual.resolution->widthUnit &&
                       expected.resolution->heightUnit ==
                           actual.resolution->heightUnit);
        if (expected.resolution->horizontal != actual.resolution->horizontal ||
            expected.resolution->vertical != actual.resolution->vertical ||
            expected.resolution->horizontalUnit !=
                actual.resolution->horizontalUnit ||
            expected.resolution->verticalUnit !=
                actual.resolution->verticalUnit ||
            expected.resolution->widthUnit != actual.resolution->widthUnit ||
            expected.resolution->heightUnit != actual.resolution->heightUnit) {
            fail(ctx, label + ": resolution fields differ");
        }
    }
    compareResources(ctx, expected, actual, label);
    compareUnknownTags(ctx, expected.globalAdditionalInfo,
                       actual.globalAdditionalInfo, true, label + " global");
    compareLayers(ctx, expected.layers, actual.layers, label);
    compareComposite(ctx, expected, actual, label);
}

struct FixtureCase {
    const char* name;
    std::uint16_t version;
};

[[nodiscard]] std::optional<psd::Document>
roundTripFixture(psdtest::Context& ctx, const FixtureCase& fixture,
                 const psd::WriteOptions& options, std::string* encoded) {
    auto input = psdtest::requireDocument(ctx, fixture.name);
    if (!input.has_value()) {
        return std::nullopt;
    }
    std::ostringstream output;
    const auto writeResult = psd::write(*input, options, output);
    if (!writeResult.ok()) {
        ctx.fail(std::string("write(") + fixture.name + ") failed: " +
                     psd::errorCodeName(writeResult.status().code) + ": " +
                     writeResult.status().message,
                 __FILE__, __LINE__);
        return std::nullopt;
    }
    const std::string bytes = output.str();
    if (encoded != nullptr) {
        *encoded = bytes;
    }
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    auto outputDocument = psd::read(span);
    if (!outputDocument.ok()) {
        ctx.fail(std::string("read(written ") + fixture.name + ") failed: " +
                     psd::errorCodeName(outputDocument.status().code) + ": " +
                     outputDocument.status().message,
                 __FILE__, __LINE__);
        return std::nullopt;
    }
    return std::move(outputDocument).value();
}

void checkSignature(psdtest::Context& ctx, const std::string& encoded,
                    std::uint16_t version, const std::string& label) {
    if (encoded.size() < 6U) {
        fail(ctx, label + ": serialized file is too short");
        return;
    }
    if (encoded.compare(0, 4, "8BPS") != 0) {
        fail(ctx, label + ": missing 8BPS signature");
    }
    const auto storedVersion = static_cast<std::uint16_t>(
        (static_cast<unsigned char>(encoded[4]) << 8U) |
        static_cast<unsigned char>(encoded[5]));
    if (storedVersion != version) {
        fail(ctx, label + ": stored version " +
                      std::to_string(storedVersion) + " != " +
                      std::to_string(version));
    }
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

PSD_TEST(writer_roundtrips_supported_fixtures) {
    const FixtureCase fixtures[] = {
        {"gray8_1x1.psd", 1},   {"gray8_rle.psd", 1},
        {"rgb8_raw.psd", 1},    {"rgb8_rle.psd", 1},
        {"rgb8_rle.psb", 2},    {"gray16_raw.psb", 2},
        {"rgb16_rle.psd", 1},   {"rgb16_lr16.psd", 1},
        {"rgba8_rle.psd", 1},   {"resources.psd", 1},
        {"cmyk8_raw.psd", 1},   {"cmyk8_rle.psd", 1},
        {"cmyk8_zip.psd", 1},   {"cmyk16_zip.psd", 1},
        {"lab8_rle.psd", 1},    {"indexed8_rle.psd", 1},
        {"ae_flattened_rgb8_raw.psd", 1}, {"ae_flattened_rgb8_rle.psd", 1},
        {"ae_masked_rgb8_rle.psd", 1},
    };

    for (const auto& fixture : fixtures) {
        auto input = psdtest::requireDocument(ctx, fixture.name);
        REQUIRE(ctx, input.has_value());

        psd::WriteOptions options;
        options.version = fixture.version;
        options.depth = 0;
        options.preserveUnknown = true;
        options.writeComposite = true;

        std::string encoded;
        auto output = roundTripFixture(ctx, fixture, options, &encoded);
        REQUIRE(ctx, output.has_value());
        checkSignature(ctx, encoded, fixture.version, fixture.name);
        compareDocuments(ctx, *input, *output,
                         std::string(fixture.name) + " round-trip");
        if (!output->diagnostics.empty()) {
            fail(ctx, std::string(fixture.name) + " round-trip produced " +
                          std::to_string(output->diagnostics.size()) +
                          " reader diagnostics");
        }
    }
}

PSD_TEST(writer_reencodes_decoded_zip_channels_as_rle) {
#if PSD_CORE_HAS_ZIP
    const char* fixtures[] = {"zip8_rgb.psd", "zip8_gray.psd",
                              "zip16_rgb.psd", "zip16_rgb.psb"};
    for (const char* name : fixtures) {
        auto input = psdtest::requireDocument(ctx, name);
        REQUIRE(ctx, input.has_value());
        REQUIRE(ctx, input->composite != nullptr);

        psd::Document expected = *input;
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
        std::ostringstream output;
        const auto writeResult = psd::write(expected, options, output);
        if (!writeResult.ok()) {
            fail(ctx, std::string(name) + ": write failed: " +
                          psd::errorCodeName(writeResult.status().code) + ": " +
                          writeResult.status().message);
            continue;
        }
        const std::string encoded = output.str();
        checkSignature(ctx, encoded, expected.header.version, name);
        const auto span = std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(encoded.data()),
            encoded.size());
        auto outputDocument = psd::read(span);
        if (!outputDocument.ok()) {
            fail(ctx, std::string(name) + ": re-read failed: " +
                          psd::errorCodeName(outputDocument.status().code));
            continue;
        }
        compareDocuments(ctx, expected, outputDocument.value(),
                         std::string(name) + " ZIP to RLE");
    }
#else
    // A no-zlib build cannot read a ZIP document at all, so there are no
    // decoded channels to re-encode.
    CHECK(ctx, true);
#endif
}

PSD_TEST(writer_reencodes_psd_as_psb) {
    auto input = psdtest::requireDocument(ctx, "rgb8_rle.psd");
    REQUIRE(ctx, input.has_value());
    psd::WriteOptions options;
    options.version = 2;
    options.depth = 0;
    std::ostringstream output;
    const auto writeResult = psd::write(*input, options, output);
    REQUIRE(ctx, writeResult.ok());
    const std::string encoded = output.str();
    checkSignature(ctx, encoded, 2, "psd-to-psb");
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(encoded.data()), encoded.size());
    auto outputDocument = psd::read(span);
    REQUIRE(ctx, outputDocument.ok());
    auto expected = *input;
    expected.header.version = 2;
    compareDocuments(ctx, expected, outputDocument.value(), "psd-to-psb");
}

PSD_TEST(writer_reencodes_psb_as_psd) {
    auto input = psdtest::requireDocument(ctx, "rgb8_rle.psb");
    REQUIRE(ctx, input.has_value());
    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    std::ostringstream output;
    const auto writeResult = psd::write(*input, options, output);
    REQUIRE(ctx, writeResult.ok());
    const std::string encoded = output.str();
    checkSignature(ctx, encoded, 1, "psb-to-psd");
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(encoded.data()), encoded.size());
    auto outputDocument = psd::read(span);
    REQUIRE(ctx, outputDocument.ok());
    auto expected = *input;
    expected.header.version = 1;
    compareDocuments(ctx, expected, outputDocument.value(), "psb-to-psd");
}

PSD_TEST(writer_16bit_layout_is_lr16) {
    const char* fixtures[] = {"rgb16_rle.psd", "rgb16_lr16.psd",
                              "gray16_raw.psb"};
    for (const char* name : fixtures) {
        auto input = psdtest::requireDocument(ctx, name);
        REQUIRE(ctx, input.has_value());
        psd::WriteOptions options;
        options.version = input->header.version;
        options.depth = 0;
        std::ostringstream output;
        const auto writeResult = psd::write(*input, options, output);
        REQUIRE(ctx, writeResult.ok());
        const std::string encoded = output.str();
        if (encoded.find("Lr16") == std::string::npos) {
            fail(ctx, std::string(name) +
                          ": 16-bit output does not use an Lr16 block");
        }
        if (encoded.find("8BPS") == std::string::npos) {
            fail(ctx, std::string(name) + ": missing 8BPS signature");
        }
    }
}

PSD_TEST(writer_fixture_matrix) {
    struct Case {
        const char* file;
        bool readable;
        bool writable;
        psd::ErrorCode expectedWriteCode;
    };
    const Case cases[] = {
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
#if PSD_CORE_HAS_ZIP
        {"bitmap1_zip.psd", true, false,
         psd::ErrorCode::UnsupportedFeature},
#else
        {"bitmap1_zip.psd", false, false, psd::ErrorCode::None},
#endif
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

    for (const auto& testCase : cases) {
        auto result = psd::read(psdtest::fixturePath(testCase.file));
        CHECK(ctx, result.ok() == testCase.readable);
        if (result.ok() != testCase.readable) {
            fail(ctx, std::string(testCase.file) + ": expected readable=" +
                          (testCase.readable ? "true" : "false"));
        }
        if (!result.ok()) {
            continue;
        }
        psd::WriteOptions options;
        options.version = result.value().header.version;
        options.depth = 0;
        std::ostringstream output;
        const auto writeResult = psd::write(result.value(), options, output);
        CHECK(ctx, writeResult.ok() == testCase.writable);
        if (testCase.writable) {
            if (!writeResult.ok()) {
                fail(ctx, std::string(testCase.file) + ": write failed: " +
                              psd::errorCodeName(writeResult.status().code));
            }
            CHECK(ctx, output.str().size() >= 6U);
            if (output.str().size() < 6U) {
                fail(ctx, std::string(testCase.file) +
                              ": successful write produced no file");
            }
        } else {
            if (writeResult.ok()) {
                fail(ctx, std::string(testCase.file) +
                              ": write unexpectedly succeeded");
            } else if (writeResult.status().code !=
                       testCase.expectedWriteCode) {
                fail(ctx, std::string(testCase.file) + ": expected " +
                              psd::errorCodeName(testCase.expectedWriteCode) +
                              ", got " +
                              psd::errorCodeName(writeResult.status().code));
            }
            CHECK(ctx, output.str().empty());
            if (!output.str().empty()) {
                fail(ctx, std::string(testCase.file) +
                              ": failed write touched the stream");
            }
        }
    }
}

PSD_TEST(writer_zip_composite_can_be_skipped) {
#if PSD_CORE_HAS_ZIP
    auto input = psdtest::requireDocument(ctx, "zip_composite.psd");
    REQUIRE(ctx, input.has_value());
    psd::WriteOptions options;
    options.writeComposite = false;
    std::ostringstream output;
    const auto writeResult = psd::write(*input, options, output);
    REQUIRE(ctx, writeResult.ok());
    const std::string bytes = output.str();
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    auto outputDocument = psd::read(span);
    REQUIRE(ctx, outputDocument.ok());
    CHECK(ctx, outputDocument.value().composite == nullptr);
    CHECK(ctx, outputDocument.value().diagnostics.count(
                   psd::DiagnosticCode::MissingComposite) >= 1U);
#else
    // Without zlib the document cannot be read, so there is nothing to skip.
    CHECK(ctx, true);
#endif
}

PSD_TEST(writer_roundtrip_without_composite) {
    auto input = psdtest::requireDocument(ctx, "rgb8_rle.psd");
    REQUIRE(ctx, input.has_value());
    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    options.writeComposite = false;
    std::ostringstream output;
    const auto writeResult = psd::write(*input, options, output);
    REQUIRE(ctx, writeResult.ok());
    const std::string bytes = output.str();
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    auto outputDocument = psd::read(span);
    REQUIRE(ctx, outputDocument.ok());
    CHECK(ctx, outputDocument.value().composite == nullptr);
    auto expected = *input;
    expected.composite.reset();
    compareDocuments(ctx, expected, outputDocument.value(),
                     "rgb8_rle.psd without composite");
}

PSD_TEST(writer_preserves_fixture_unknown_blocks) {
    auto input = psdtest::requireDocument(ctx, "rgb8_rle.psd");
    REQUIRE(ctx, input.has_value());
    psd::WriteOptions options;
    options.version = 1;
    options.depth = 0;
    std::ostringstream output;
    const auto writeResult = psd::write(*input, options, output);
    REQUIRE(ctx, writeResult.ok());
    const std::string bytes = output.str();
    const auto span = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
    auto outputDocument = psd::read(span);
    REQUIRE(ctx, outputDocument.ok());
    REQUIRE(ctx, outputDocument.value().layers.size() == 2U);
    const auto& layer = outputDocument.value().layers[0].children[0].children[0];
    bool sawOdd = false;
    bool sawEven = false;
    for (const auto& tag : layer.additionalInfo) {
        if (psd::fourccToString(tag.key) == "zzzz") {
            sawOdd = true;
            if (tag.data.size() != 3U ||
                std::to_integer<int>(tag.data[0]) != 0x6F) {
                fail(ctx, "zzzz block data changed");
            }
        } else if (psd::fourccToString(tag.key) == "zzzy") {
            sawEven = true;
            if (tag.data.size() != 2U) {
                fail(ctx, "zzzy block data changed");
            }
        }
    }
    CHECK(ctx, sawOdd);
    CHECK(ctx, sawEven);

    options.preserveUnknown = false;
    std::ostringstream droppedOutput;
    psd::Diagnostics diagnostics;
    const auto dropped = psd::write(*input, options, droppedOutput,
                                    &diagnostics);
    REQUIRE(ctx, dropped.ok());
    const std::string droppedBytes = droppedOutput.str();
    const auto droppedSpan = std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(droppedBytes.data()),
        droppedBytes.size());
    auto droppedDocument = psd::read(droppedSpan);
    REQUIRE(ctx, droppedDocument.ok());
    REQUIRE(ctx, droppedDocument.value().layers.size() == 2U);
    const auto& droppedLayer =
        droppedDocument.value().layers[0].children[0].children[0];
    for (const auto& tag : droppedLayer.additionalInfo) {
        const std::string key = psd::fourccToString(tag.key);
        if (key == "zzzz" || key == "zzzy") {
            fail(ctx, "unknown layer block survived preserveUnknown=false");
        }
    }
    CHECK(ctx, diagnostics.count(
                   psd::DiagnosticCode::PreservationDropped) >= 2U);
}
