// SPDX-License-Identifier: BSD-2-Clause
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

using psdtest::requireFailure;

namespace {

bool codeIsOneOf(psd::ErrorCode code,
                 std::initializer_list<psd::ErrorCode> allowed) {
    for (const auto candidate : allowed) {
        if (candidate == code) {
            return true;
        }
    }
    return false;
}

} // namespace

PSD_TEST(malformed_inputs_fail_cleanly) {
    struct Case {
        const char* file;
        std::initializer_list<psd::ErrorCode> allowed;
    };
    const Case cases[] = {
        {"truncated_header.psd", {psd::ErrorCode::Truncated}},
        {"truncated_layers.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"truncated_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"bad_signature.psd", {psd::ErrorCode::InvalidSignature}},
        {"bad_version.psd", {psd::ErrorCode::UnsupportedVersion}},
        {"zero_size.psd", {psd::ErrorCode::InvalidHeader}},
        {"bad_depth.psd", {psd::ErrorCode::UnsupportedFeature}},
        {"bitmap1_bad_depth.psd", {psd::ErrorCode::InvalidHeader}},
        {"indexed8_bad_depth.psd", {psd::ErrorCode::InvalidHeader}},
        {"multichannel8_bad_depth.psd", {psd::ErrorCode::InvalidHeader}},
        {"cmyk8_bad_channels.psd", {psd::ErrorCode::InvalidHeader}},
        {"cmyk8_missing_plane.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"unknown_mode.psd", {psd::ErrorCode::UnsupportedFeature}},
        {"indexed8_bad_palette_length.psd", {psd::ErrorCode::Truncated}},
        {"psb_bad_channel_length.psb",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"bad_resource_length.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"bad_rle.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
#if PSD_CORE_HAS_ZIP
        {"bad_zip_layer_stream.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"short_zip_layer.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"oversized_zip_layer.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"truncated_zip_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"corrupt_zip_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
        {"oversized_zip_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}},
#else
        // Without zlib the ZIP payload never reaches its validator: the read
        // stops at the unsupported feature first, for corrupt files too.
        {"bad_zip_layer_stream.psd", {psd::ErrorCode::UnsupportedFeature}},
        {"short_zip_layer.psd", {psd::ErrorCode::UnsupportedFeature}},
        {"oversized_zip_layer.psd", {psd::ErrorCode::UnsupportedFeature}},
        {"truncated_zip_composite.psd",
         {psd::ErrorCode::UnsupportedFeature}},
        {"corrupt_zip_composite.psd", {psd::ErrorCode::UnsupportedFeature}},
        {"oversized_zip_composite.psd",
         {psd::ErrorCode::UnsupportedFeature}},
#endif
    };
    for (const auto& testCase : cases) {
        auto status = requireFailure(ctx, testCase.file);
        REQUIRE(ctx, status.has_value());
        const bool allowed = codeIsOneOf(status->code, testCase.allowed);
        if (!allowed) {
            ctx.fail(std::string(testCase.file) + " returned " +
                         psd::errorCodeName(status->code) + ": " +
                         status->message,
                     __FILE__, __LINE__);
        }
        CHECK(ctx, allowed);
        CHECK(ctx, !status->message.empty());
    }
}

PSD_TEST(oversized_document_hits_memory_budget) {
    psd::ReadOptions tight;
    tight.memoryBudget = 4096;
    auto status = requireFailure(ctx, "huge_dims.psd", tight);
    REQUIRE(ctx, status.has_value());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded),
             static_cast<int>(status->code));
    // Without a caller budget the default still bounds the allocation; the
    // tiny file is then reported as truncated rather than allocating 900 MB.
    auto status2 = requireFailure(ctx, "huge_dims.psd");
    REQUIRE(ctx, status2.has_value());
    CHECK(ctx, codeIsOneOf(status2->code,
                           {psd::ErrorCode::Truncated,
                            psd::ErrorCode::MemoryBudgetExceeded}));
}

PSD_TEST(truncation_prefixes_never_crash) {
    const auto full = psdtest::readFixtureBytes("gray8_1x1.psd");
    REQUIRE(ctx, !full.empty());
    for (std::size_t length = 0; length < full.size(); ++length) {
        const auto result =
            psd::read(std::span<const std::byte>(full.data(), length));
        CHECK(ctx, result.ok() || !result.status().message.empty());
    }

    const auto rich = psdtest::readFixtureBytes("resources.psd");
    REQUIRE(ctx, !rich.empty());
    for (std::size_t length = 0; length < rich.size(); length += 7) {
        const auto result =
            psd::read(std::span<const std::byte>(rich.data(), length));
        CHECK(ctx, result.ok() || !result.status().message.empty());
    }
}

PSD_TEST(missing_file_is_io_error) {
    const auto path = psdtest::fixturePath("does-not-exist.psd");
    auto result = psd::read(path);
    CHECK(ctx, !result.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::IoError),
             static_cast<int>(result.status().code));
    CHECK(ctx, !result.status().message.empty());
}

PSD_TEST(diagnostic_offsets_are_populated) {
    psd::ReadOptions tight;
    tight.memoryBudget = 4096;
    auto result = psd::read(psdtest::fixturePath("huge_dims.psd"), tight);
    REQUIRE(ctx, !result.ok());
    CHECK(ctx, result.status().offset != 0U);
}
