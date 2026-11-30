// SPDX-License-Identifier: BSD-2-Clause
//
// Regression tests for failures found by the libFuzzer targets and by
// sanitizer review of the parser. Inputs are built in memory so the exact
// shape that triggered each failure stays visible.
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Bytes = std::vector<std::byte>;

void appendU16(Bytes& out, std::uint16_t value) {
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(value & 0xFFU));
}

void appendU32(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::byte>((value >> 24U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 16U) & 0xFFU));
    out.push_back(static_cast<std::byte>((value >> 8U) & 0xFFU));
    out.push_back(static_cast<std::byte>(value & 0xFFU));
}

void appendI32(Bytes& out, std::int32_t value) {
    appendU32(out, static_cast<std::uint32_t>(value));
}

void appendFourcc(Bytes& out, std::string_view text) {
    for (const char value : text) {
        out.push_back(static_cast<std::byte>(
            static_cast<unsigned char>(value)));
    }
}

void appendBytes(Bytes& out, const Bytes& bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}

/// One flat layer record with no channels. `divider` is the lsct type:
/// 3 = bounding (group open), 1 = open folder (group close).
[[nodiscard]] Bytes layerRecord(const psd::Rect& rect,
                                std::optional<std::uint32_t> divider) {
    Bytes record;
    appendI32(record, rect.top);
    appendI32(record, rect.left);
    appendI32(record, rect.bottom);
    appendI32(record, rect.right);
    appendU16(record, 0); // channel count
    appendFourcc(record, "8BIM");
    appendFourcc(record, "norm");
    record.push_back(std::byte{255}); // opacity
    record.push_back(std::byte{0});   // clipping
    record.push_back(std::byte{0});   // flags
    record.push_back(std::byte{0});   // filler

    Bytes extra;
    appendU32(extra, 0); // mask data length
    appendU32(extra, 0); // blending ranges length
    extra.push_back(std::byte{0}); // empty Pascal name
    extra.insert(extra.end(), 3U, std::byte{0}); // name padding
    if (divider.has_value()) {
        appendFourcc(extra, "8BIM");
        appendFourcc(extra, "lsct");
        appendU32(extra, 4);
        appendU32(extra, *divider);
    }
    appendU32(record, static_cast<std::uint32_t>(extra.size()));
    appendBytes(record, extra);
    return record;
}

[[nodiscard]] Bytes minimalPsd(const Bytes& layerInfoBody) {
    Bytes file;
    appendFourcc(file, "8BPS");
    appendU16(file, 1); // PSD
    file.insert(file.end(), 6U, std::byte{0});
    appendU16(file, 1); // channels
    appendU32(file, 1); // height
    appendU32(file, 1); // width
    appendU16(file, 8); // depth
    appendU16(file, 1); // grayscale
    appendU32(file, 0); // color mode data length
    appendU32(file, 0); // image resources length

    Bytes layerAndMask;
    appendU32(layerAndMask,
              static_cast<std::uint32_t>(layerInfoBody.size()));
    appendBytes(layerAndMask, layerInfoBody);
    appendU32(layerAndMask, 0); // global layer mask length
    appendU32(file, static_cast<std::uint32_t>(layerAndMask.size()));
    appendBytes(file, layerAndMask);

    appendU16(file, 0); // raw composite
    file.push_back(std::byte{0});
    return file;
}

[[nodiscard]] std::size_t layerCountAndDepth(const psd::Document& document,
                                             std::size_t* maxDepth) {
    std::size_t count = 0;
    std::size_t deepest = 0;
    std::vector<std::pair<const psd::Layer*, std::size_t>> stack;
    for (const auto& layer : document.layers) {
        stack.emplace_back(&layer, 1U);
    }
    while (!stack.empty()) {
        const auto [layer, depth] = stack.back();
        stack.pop_back();
        ++count;
        if (depth > deepest) {
            deepest = depth;
        }
        for (const auto& child : layer->children) {
            stack.emplace_back(&child, depth + 1U);
        }
    }
    if (maxDepth != nullptr) {
        *maxDepth = deepest;
    }
    return count;
}

[[nodiscard]] psd::Document nestedGroups(std::uint32_t levels) {
    psd::Document document;
    document.header.version = 1;
    document.header.channels = 1;
    document.header.width = 1;
    document.header.height = 1;
    document.header.depth = 8;
    document.header.colorMode =
        static_cast<std::uint16_t>(psd::ColorMode::Grayscale);

    psd::Layer inner;
    bool first = true;
    for (std::uint32_t level = 0; level < levels; ++level) {
        psd::Layer group;
        group.name = "Group";
        group.kind = psd::LayerKind::Group;
        if (!first) {
            group.children.push_back(std::move(inner));
        }
        first = false;
        inner = std::move(group);
    }
    document.layers.push_back(std::move(inner));
    return document;
}

} // namespace

PSD_TEST(fuzz_deep_group_nesting_is_bounded) {
    constexpr std::uint32_t kGroups = psd::kMaxLayerDepth + 1U;
    Bytes body;
    appendU16(body, static_cast<std::uint16_t>(2U * kGroups));
    const psd::Rect empty;
    for (std::uint32_t index = 0; index < kGroups; ++index) {
        appendBytes(body, layerRecord(empty, 3U));
    }
    for (std::uint32_t index = 0; index < kGroups; ++index) {
        appendBytes(body, layerRecord(empty, 1U));
    }
    while ((body.size() % 4U) != 0U) {
        body.push_back(std::byte{0});
    }
    const Bytes file = minimalPsd(body);

    auto result = psd::read(std::span<const std::byte>(file));
    REQUIRE(ctx, result.ok());
    const psd::Document& document = result.value();
    std::size_t maxDepth = 0;
    const std::size_t layers = layerCountAndDepth(document, &maxDepth);
    CHECK_EQ(ctx, layers, static_cast<std::size_t>(kGroups));
    CHECK(ctx, maxDepth <= psd::kMaxLayerDepth);
    CHECK(ctx, document.diagnostics.count(
                   psd::DiagnosticCode::LayerStructureRepaired) >= 1U);
}

PSD_TEST(fuzz_group_child_at_depth_limit_is_flattened) {
    // Found by psd-fuzz-reader: a non-group record inside the deepest allowed
    // group was attached at depth kMaxLayerDepth+1. Children of the deepest
    // group must be flattened as siblings, not nested.
    constexpr std::uint32_t kGroups = psd::kMaxLayerDepth;
    Bytes body;
    appendU16(body, static_cast<std::uint16_t>(2U * kGroups + 1U));
    const psd::Rect empty;
    for (std::uint32_t index = 0; index < kGroups; ++index) {
        appendBytes(body, layerRecord(empty, 3U));
    }
    appendBytes(body, layerRecord(empty, std::nullopt));
    for (std::uint32_t index = 0; index < kGroups; ++index) {
        appendBytes(body, layerRecord(empty, 1U));
    }
    while ((body.size() % 4U) != 0U) {
        body.push_back(std::byte{0});
    }
    const Bytes file = minimalPsd(body);

    auto result = psd::read(std::span<const std::byte>(file));
    REQUIRE(ctx, result.ok());
    std::size_t maxDepth = 0;
    const std::size_t layers = layerCountAndDepth(result.value(), &maxDepth);
    CHECK_EQ(ctx, layers, static_cast<std::size_t>(kGroups) + 1U);
    CHECK(ctx, maxDepth <= psd::kMaxLayerDepth);
    CHECK(ctx, result.value().diagnostics.count(
                   psd::DiagnosticCode::LayerStructureRepaired) >= 1U);
}

PSD_TEST(fuzz_alpha_without_layer_section_stays_transparent) {
    // Found by psd-fuzz-reader: an RGB document with four composite channels
    // and a zero-length layer-and-mask section reported mergedTransparency
    // false, so a write/read round-trip changed the model.
    const auto bytes =
        psdtest::readFixtureBytes("fuzz/alpha_empty_layer_section.psd");
    REQUIRE(ctx, !bytes.empty());
    auto result = psd::read(std::span<const std::byte>(bytes));
    REQUIRE(ctx, result.ok());
    const psd::Document& document = result.value();
    CHECK_EQ(ctx, document.header.channels, 4);
    CHECK_EQ(ctx, document.header.colorChannels(), 3);
    CHECK(ctx, document.mergedTransparency);
    CHECK(ctx, document.layers.empty());

    psd::WriteOptions options;
    options.version = document.header.version;
    options.writeComposite = document.composite != nullptr;
    std::ostringstream output(std::ios::out | std::ios::binary);
    REQUIRE(ctx, psd::write(document, options, output).ok());
    const std::string encoded = output.str();
    auto reread = psd::read(std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(encoded.data()), encoded.size()));
    REQUIRE(ctx, reread.ok());
    CHECK(ctx, reread.value().mergedTransparency);
}

PSD_TEST(fuzz_extreme_layer_rectangle_is_rejected) {
    const psd::Rect extreme{
        0, std::numeric_limits<std::int32_t>::min(), 1,
        std::numeric_limits<std::int32_t>::max()};
    // Saturating accessors must not signed-overflow before validation.
    CHECK_EQ(ctx, extreme.width(), std::numeric_limits<std::int32_t>::max());
    const psd::Rect tall{
        std::numeric_limits<std::int32_t>::min(), 0,
        std::numeric_limits<std::int32_t>::max(), 1};
    CHECK_EQ(ctx, tall.height(), std::numeric_limits<std::int32_t>::max());

    Bytes body;
    appendU16(body, 1);
    appendBytes(body, layerRecord(extreme, std::nullopt));
    while ((body.size() % 4U) != 0U) {
        body.push_back(std::byte{0});
    }
    const Bytes file = minimalPsd(body);

    auto result = psd::read(std::span<const std::byte>(file));
    REQUIRE(ctx, !result.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::Malformed),
             static_cast<int>(result.status().code));
}

PSD_TEST(fuzz_writer_depth_limit_matches_reader) {
    const psd::Document accepted = nestedGroups(psd::kMaxLayerDepth);
    psd::WriteOptions options;
    options.version = 1;
    options.writeComposite = false;
    std::ostringstream output(std::ios::out | std::ios::binary);
    const auto written = psd::write(accepted, options, output);
    REQUIRE(ctx, written.ok());
    const std::string encoded = output.str();
    auto reread = psd::read(std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(encoded.data()), encoded.size()));
    REQUIRE(ctx, reread.ok());
    CHECK_EQ(ctx, layerCountAndDepth(reread.value(), nullptr),
             static_cast<std::size_t>(psd::kMaxLayerDepth));

    const psd::Document rejected = nestedGroups(psd::kMaxLayerDepth + 1U);
    std::ostringstream rejectedOutput(std::ios::out | std::ios::binary);
    const auto rejectedResult =
        psd::write(rejected, options, rejectedOutput);
    REQUIRE(ctx, !rejectedResult.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::UnsupportedFeature),
             static_cast<int>(rejectedResult.status().code));
    CHECK(ctx, rejectedOutput.str().empty());
}
