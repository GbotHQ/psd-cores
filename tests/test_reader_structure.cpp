// SPDX-License-Identifier: BSD-2-Clause
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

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

PSD_TEST(structure_rgb8_rle) {
    auto document = requireDocument(ctx, "rgb8_rle.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;

    CHECK_EQ(ctx, doc.header.version, 1);
    CHECK_EQ(ctx, doc.header.channels, 3);
    CHECK_EQ(ctx, doc.header.width, 9U);
    CHECK_EQ(ctx, doc.header.height, 7U);
    CHECK_EQ(ctx, doc.header.depth, 8);
    CHECK_EQ(ctx, doc.header.colorMode, 3);
    CHECK(ctx, doc.header.mode() == psd::ColorMode::RGB);
    CHECK(ctx, !doc.mergedTransparency);
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);

    REQUIRE(ctx, doc.composite != nullptr);
    CHECK_EQ(ctx, doc.composite->channels.size(), 3U);
    CHECK_EQ(ctx, doc.composite->compression, 1);

    REQUIRE(ctx, doc.layers.size() == 2U);
    const auto& outer = doc.layers[0];
    CHECK(ctx, outer.kind == psd::LayerKind::Group);
    CHECK_EQ(ctx, outer.name, std::string("Outer"));
    CHECK_EQ(ctx, outer.unicodeName, std::string("Outer"));
    CHECK_EQ(ctx, outer.psdId, 101);
    CHECK_EQ(ctx, outer.opacity, 180);
    CHECK_EQ(ctx, blend(outer), std::string("mul "));
    CHECK(ctx, outer.isGroup());
    CHECK(ctx, outer.visible());
    CHECK(ctx, outer.divider == psd::SectionDivider::OpenFolder);
    REQUIRE(ctx, outer.groupSection.has_value());
    CHECK_EQ(ctx, outer.groupSection->rect.top, 0);
    CHECK_EQ(ctx, outer.groupSection->rect.right, 0);
    CHECK_EQ(ctx, outer.groupSection->serializedIndex, 0);
    REQUIRE(ctx, outer.groupSection->channels.size() >= 3U);
    CHECK(ctx, outer.groupSection->additionalInfo.size() >= 1U);
    bool sawBoundingDivider = false;
    for (const auto& tag : outer.groupSection->additionalInfo) {
        if (psd::fourccToString(tag.key) == "lsct" &&
            tag.data.size() >= 4U &&
            std::to_integer<int>(tag.data[3]) == 3) {
            sawBoundingDivider = true;
        }
    }
    CHECK(ctx, sawBoundingDivider);
    REQUIRE(ctx, outer.children.size() == 1U);

    const auto& inner = outer.children[0];
    CHECK(ctx, inner.kind == psd::LayerKind::Group);
    CHECK_EQ(ctx, inner.name, std::string("Inner"));
    CHECK_EQ(ctx, inner.psdId, 102);
    CHECK_EQ(ctx, inner.opacity, 90);
    CHECK_EQ(ctx, blend(inner), std::string("scrn"));
    REQUIRE(ctx, inner.children.size() == 1U);

    const auto& layerA = inner.children[0];
    CHECK(ctx, layerA.kind == psd::LayerKind::Pixel);
    CHECK_EQ(ctx, layerA.name, std::string("Léger"));
    CHECK_EQ(ctx, layerA.unicodeName, std::string("Léger"));
    CHECK_EQ(ctx, layerA.displayName(), std::string("Léger"));
    CHECK_EQ(ctx, layerA.psdId, 103);
    CHECK_EQ(ctx, layerA.rect.top, 2);
    CHECK_EQ(ctx, layerA.rect.left, 3);
    CHECK_EQ(ctx, layerA.rect.bottom, 4);
    CHECK_EQ(ctx, layerA.rect.right, 6);
    CHECK_EQ(ctx, layerA.opacity, 200);
    CHECK_EQ(ctx, layerA.fillOpacity, 128);
    CHECK_EQ(ctx, layerA.clipping, 1);
    CHECK(ctx, !layerA.visible());
    CHECK(ctx, layerA.transparencyProtected() == false);
    CHECK_EQ(ctx, blend(layerA), std::string("mul "));
    REQUIRE(ctx, layerA.mask.has_value());
    CHECK_EQ(ctx, layerA.mask->rect.top, 1);
    CHECK_EQ(ctx, layerA.mask->rect.left, 1);
    CHECK_EQ(ctx, layerA.mask->rect.bottom, 3);
    CHECK_EQ(ctx, layerA.mask->rect.right, 4);
    CHECK_EQ(ctx, layerA.mask->flags, 7);
    CHECK(ctx, layerA.mask->positionRelativeToLayer());
    CHECK(ctx, layerA.mask->disabled());
    CHECK(ctx, layerA.mask->inverted());
    CHECK_EQ(ctx, layerA.mask->defaultColor, 0);

    REQUIRE(ctx, layerA.channels.size() >= 4U);
    const psd::Channel* maskChannel = nullptr;
    for (const auto& channel : layerA.channels) {
        if (channel.id == -2) {
            maskChannel = &channel;
        }
    }
    REQUIRE(ctx, maskChannel != nullptr);
    REQUIRE(ctx, maskChannel->decoded());
    CHECK_EQ(ctx, maskChannel->data->width, 3U);
    CHECK_EQ(ctx, maskChannel->data->height, 2U);

    const auto* unknownTag = findTag(layerA, "zzzz");
    REQUIRE(ctx, unknownTag != nullptr);
    CHECK_EQ(ctx, unknownTag->data.size(), 3U);
    CHECK_EQ(ctx, std::to_integer<int>(unknownTag->data[0]), 0x6F);
    const auto* followingTag = findTag(layerA, "zzzy");
    REQUIRE(ctx, followingTag != nullptr);
    CHECK_EQ(ctx, followingTag->data.size(), 2U);
    CHECK(ctx, findTag(layerA, "lyid") != nullptr);
    CHECK(ctx, findTag(layerA, "luni") != nullptr);

    const auto& layerB = doc.layers[1];
    CHECK(ctx, layerB.kind == psd::LayerKind::Pixel);
    CHECK_EQ(ctx, layerB.psdId, 104);
    CHECK_EQ(ctx, layerB.unicodeName, std::string("日本語"));
    CHECK_EQ(ctx, layerB.rect.bottom, 7);
    CHECK_EQ(ctx, layerB.rect.right, 9);
    CHECK_EQ(ctx, layerB.children.size(), 0U);
}

PSD_TEST(structure_psb) {
    auto document = requireDocument(ctx, "rgb8_rle.psb");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.header.version, 2);
    CHECK(ctx, doc.header.isPsb());
    CHECK_EQ(ctx, doc.header.width, 6U);
    CHECK_EQ(ctx, doc.header.height, 4U);
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    CHECK_EQ(ctx, doc.layers.size(), 2U);
    REQUIRE(ctx, doc.layers.size() == 2U);
    CHECK(ctx, doc.layers[0].isGroup());
    CHECK_EQ(ctx, doc.layers[0].psdId, 101);
    REQUIRE(ctx, doc.layers[0].children.size() == 1U);
    CHECK_EQ(ctx, doc.layers[0].children[0].psdId, 102);
    CHECK_EQ(ctx, doc.layers[1].psdId, 104);
}

PSD_TEST(structure_16bit_lr16) {
    auto document = requireDocument(ctx, "rgb16_lr16.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.header.depth, 16);
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);
    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto& layer = doc.layers[0];
    CHECK_EQ(ctx, layer.name, std::string("Deep"));
    CHECK_EQ(ctx, layer.psdId, 401);
    CHECK_EQ(ctx, layer.rect.right, 5);
    CHECK_EQ(ctx, layer.rect.bottom, 4);
    REQUIRE(ctx, layer.channels.size() >= 3U);
    const psd::Channel* channel0 = nullptr;
    for (const auto& channel : layer.channels) {
        if (channel.id == 0) {
            channel0 = &channel;
        }
    }
    REQUIRE(ctx, channel0 != nullptr);
    REQUIRE(ctx, channel0->decoded());
    CHECK_EQ(ctx, channel0->data->depth, 16);
}

PSD_TEST(resources_and_unknown_blocks) {
    auto document = requireDocument(ctx, "resources.psd");
    REQUIRE(ctx, document.has_value());
    const auto& doc = *document;
    CHECK_EQ(ctx, doc.diagnostics.size(), 0U);

    const auto* resolutionResource = doc.findResource(1005);
    REQUIRE(ctx, resolutionResource != nullptr);
    REQUIRE(ctx, doc.resolution.has_value());
    CHECK_EQ(ctx, static_cast<int>(doc.resolution->horizontal), 300);
    CHECK_EQ(ctx, static_cast<int>(doc.resolution->vertical), 300);
    CHECK_EQ(ctx, doc.resolution->horizontalUnit, 1);
    CHECK_EQ(ctx, doc.resolution->verticalUnit, 1);

    const auto* icc = doc.iccProfile();
    REQUIRE(ctx, icc != nullptr);
    REQUIRE(ctx, icc->data.size() >= 4U);
    CHECK_EQ(ctx, std::to_integer<int>(icc->data[0]), 0x49); // 'I'
    CHECK_EQ(ctx, std::to_integer<int>(icc->data[3]), 0x21); // '!'

    const auto* unknownResource = doc.findResource(0x7F00);
    REQUIRE(ctx, unknownResource != nullptr);
    CHECK_EQ(ctx, unknownResource->data.size(), 21U);
    CHECK_EQ(ctx, std::string(reinterpret_cast<const char*>(
                   unknownResource->data.data()),
               21U),
             std::string("PSD-CORE-UNKNOWN-ODD!"));

    REQUIRE(ctx, doc.layers.size() == 1U);
    const auto* oddTag = findTag(doc.layers[0], "qrst");
    REQUIRE(ctx, oddTag != nullptr);
    CHECK_EQ(ctx, oddTag->data.size(), 1U);
    CHECK_EQ(ctx, std::to_integer<int>(oddTag->data[0]), 'x');

}
