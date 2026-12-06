// SPDX-License-Identifier: BSD-2-Clause
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"

#include <cstdint>
#include <string>

using psdtest::requireDocument;

namespace {

const psd::AdditionalInfo* findTag(const psd::Layer& layer,
                                   const char* key) {
    for (const auto& tag : layer.additionalInfo) {
        bool matches = true;
        for (int i = 0; i < 4; ++i) {
            if (tag.key[static_cast<std::size_t>(i)] != key[i]) {
                matches = false;
                break;
            }
        }
        if (matches) {
            return &tag;
        }
    }
    return nullptr;
}

std::string blend(const psd::Layer& layer) {
    return psd::fourccToString(layer.blendMode);
}

} // namespace

TEST_CASE("structure_rgb8_rle", "[unit]") {
    const psd::Document doc = requireDocument("rgb8_rle.psd");

    CHECK(doc.header.version == 1);
    CHECK(doc.header.channels == 3);
    CHECK(doc.header.width == 9U);
    CHECK(doc.header.height == 7U);
    CHECK(doc.header.depth == 8);
    CHECK(doc.header.colorMode == 3);
    CHECK(doc.header.mode() == psd::ColorMode::RGB);
    CHECK(!doc.mergedTransparency);
    CHECK(doc.diagnostics.size() == 0U);

    REQUIRE(doc.composite != nullptr);
    CHECK(doc.composite->channels.size() == 3U);
    CHECK(doc.composite->compression == 1);

    REQUIRE(doc.layers.size() == 2U);
    const auto& outer = doc.layers[0];
    CHECK(outer.kind == psd::LayerKind::Group);
    CHECK(outer.name == std::string("Outer"));
    CHECK(outer.unicodeName == std::string("Outer"));
    CHECK(outer.psdId == 101);
    CHECK(outer.opacity == 180);
    CHECK(blend(outer) == std::string("mul "));
    CHECK(outer.isGroup());
    CHECK(outer.visible());
    CHECK(outer.divider == psd::SectionDivider::OpenFolder);
    REQUIRE(outer.groupSection.has_value());
    CHECK(outer.groupSection->rect.top == 0);
    CHECK(outer.groupSection->rect.right == 0);
    CHECK(outer.groupSection->serializedIndex == 0);
    REQUIRE(outer.groupSection->channels.size() >= 3U);
    CHECK(outer.groupSection->additionalInfo.size() >= 1U);
    bool sawBoundingDivider = false;
    for (const auto& tag : outer.groupSection->additionalInfo) {
        if (psd::fourccToString(tag.key) == "lsct" &&
            tag.data.size() >= 4U &&
            std::to_integer<int>(tag.data[3]) == 3) {
            sawBoundingDivider = true;
        }
    }
    CHECK(sawBoundingDivider);
    REQUIRE(outer.children.size() == 1U);

    const auto& inner = outer.children[0];
    CHECK(inner.kind == psd::LayerKind::Group);
    CHECK(inner.name == std::string("Inner"));
    CHECK(inner.psdId == 102);
    CHECK(inner.opacity == 90);
    CHECK(blend(inner) == std::string("scrn"));
    REQUIRE(inner.children.size() == 1U);

    const auto& layerA = inner.children[0];
    CHECK(layerA.kind == psd::LayerKind::Pixel);
    CHECK(layerA.name == std::string("Léger"));
    CHECK(layerA.unicodeName == std::string("Léger"));
    CHECK(layerA.displayName() == std::string("Léger"));
    CHECK(layerA.psdId == 103);
    CHECK(layerA.rect.top == 2);
    CHECK(layerA.rect.left == 3);
    CHECK(layerA.rect.bottom == 4);
    CHECK(layerA.rect.right == 6);
    CHECK(layerA.opacity == 200);
    CHECK(layerA.fillOpacity == 128);
    CHECK(layerA.clipping == 1);
    CHECK(!layerA.visible());
    CHECK(layerA.transparencyProtected() == false);
    CHECK(blend(layerA) == std::string("mul "));
    REQUIRE(layerA.mask.has_value());
    CHECK(layerA.mask->rect.top == 1);
    CHECK(layerA.mask->rect.left == 1);
    CHECK(layerA.mask->rect.bottom == 3);
    CHECK(layerA.mask->rect.right == 4);
    CHECK(layerA.mask->flags == 7);
    CHECK(layerA.mask->positionRelativeToLayer());
    CHECK(layerA.mask->disabled());
    CHECK(layerA.mask->inverted());
    CHECK(layerA.mask->defaultColor == 0);

    REQUIRE(layerA.channels.size() >= 4U);
    const psd::Channel* maskChannel = nullptr;
    for (const auto& channel : layerA.channels) {
        if (channel.id == -2) {
            maskChannel = &channel;
        }
    }
    REQUIRE(maskChannel != nullptr);
    REQUIRE(maskChannel->decoded());
    CHECK(maskChannel->data->width == 3U);
    CHECK(maskChannel->data->height == 2U);

    const auto* unknownTag = findTag(layerA, "zzzz");
    REQUIRE(unknownTag != nullptr);
    CHECK(unknownTag->data.size() == 3U);
    CHECK(std::to_integer<int>(unknownTag->data[0]) == 0x6F);
    const auto* followingTag = findTag(layerA, "zzzy");
    REQUIRE(followingTag != nullptr);
    CHECK(followingTag->data.size() == 2U);
    CHECK(findTag(layerA, "lyid") != nullptr);
    CHECK(findTag(layerA, "luni") != nullptr);

    const auto& layerB = doc.layers[1];
    CHECK(layerB.kind == psd::LayerKind::Pixel);
    CHECK(layerB.psdId == 104);
    CHECK(layerB.unicodeName == std::string("日本語"));
    CHECK(layerB.rect.bottom == 7);
    CHECK(layerB.rect.right == 9);
    CHECK(layerB.children.size() == 0U);
}

TEST_CASE("structure_psb", "[unit]") {
    const psd::Document doc = requireDocument("rgb8_rle.psb");
    CHECK(doc.header.version == 2);
    CHECK(doc.header.isPsb());
    CHECK(doc.header.width == 6U);
    CHECK(doc.header.height == 4U);
    CHECK(doc.diagnostics.size() == 0U);
    CHECK(doc.layers.size() == 2U);
    REQUIRE(doc.layers.size() == 2U);
    CHECK(doc.layers[0].isGroup());
    CHECK(doc.layers[0].psdId == 101);
    REQUIRE(doc.layers[0].children.size() == 1U);
    CHECK(doc.layers[0].children[0].psdId == 102);
    CHECK(doc.layers[1].psdId == 104);
}

TEST_CASE("structure_16bit_lr16", "[unit]") {
    const psd::Document doc = requireDocument("rgb16_lr16.psd");
    CHECK(doc.header.depth == 16);
    CHECK(doc.diagnostics.size() == 0U);
    REQUIRE(doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    CHECK(layer.name == std::string("Deep"));
    CHECK(layer.psdId == 401);
    CHECK(layer.rect.right == 5);
    CHECK(layer.rect.bottom == 4);
    REQUIRE(layer.channels.size() >= 3U);
    const psd::Channel* channel0 = nullptr;
    for (const auto& channel : layer.channels) {
        if (channel.id == 0) {
            channel0 = &channel;
        }
    }
    REQUIRE(channel0 != nullptr);
    REQUIRE(channel0->decoded());
    CHECK(channel0->data->depth == 16);
}

TEST_CASE("resources_and_unknown_blocks", "[unit]") {
    const psd::Document doc = requireDocument("resources.psd");
    CHECK(doc.diagnostics.size() == 0U);

    const auto* resolutionResource = doc.findResource(1005);
    REQUIRE(resolutionResource != nullptr);
    REQUIRE(doc.resolution.has_value());
    CHECK(static_cast<int>(doc.resolution->horizontal) == 300);
    CHECK(static_cast<int>(doc.resolution->vertical) == 300);
    CHECK(doc.resolution->horizontalUnit == 1);
    CHECK(doc.resolution->verticalUnit == 1);

    const auto* icc = doc.iccProfile();
    REQUIRE(icc != nullptr);
    REQUIRE(icc->data.size() >= 4U);
    CHECK(std::to_integer<int>(icc->data[0]) == 0x49); // 'I'
    CHECK(std::to_integer<int>(icc->data[3]) == 0x21); // '!'

    const auto* unknownResource = doc.findResource(0x7F00);
    REQUIRE(unknownResource != nullptr);
    CHECK(unknownResource->data.size() == 21U);
    CHECK(std::string(reinterpret_cast<const char*>(
                   unknownResource->data.data()),
               21U) == std::string("PSD-CORE-UNKNOWN-ODD!"));

    REQUIRE(doc.layers.size() == 1U);
    const auto* oddTag = findTag(doc.layers[0], "qrst");
    REQUIRE(oddTag != nullptr);
    CHECK(oddTag->data.size() == 1U);
    CHECK(std::to_integer<int>(oddTag->data[0]) == 'x');

}
