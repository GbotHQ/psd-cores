// SPDX-License-Identifier: BSD-2-Clause
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"

#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

using psdtest::requireFailure;

namespace {

bool codeIsOneOf(psd::ErrorCode code, std::span<const psd::ErrorCode> allowed) {
    for (const auto candidate : allowed) {
        if (candidate == code) {
            return true;
        }
    }
    return false;
}

struct MalformedCase {
    const char* file;
    std::array<psd::ErrorCode, 2> allowed;
    std::size_t allowedCount;
};

std::ostream& operator<<(std::ostream& out, const MalformedCase& testCase) {
    return out << testCase.file;
}

std::vector<MalformedCase> malformedCases() {
    return {
        {"truncated_header.psd", {psd::ErrorCode::Truncated}, 1},
        {"truncated_layers.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"truncated_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"bad_signature.psd", {psd::ErrorCode::InvalidSignature}, 1},
        {"bad_version.psd", {psd::ErrorCode::UnsupportedVersion}, 1},
        {"zero_size.psd", {psd::ErrorCode::InvalidHeader}, 1},
        {"bad_depth.psd", {psd::ErrorCode::UnsupportedFeature}, 1},
        {"bitmap1_bad_depth.psd", {psd::ErrorCode::InvalidHeader}, 1},
        {"indexed8_bad_depth.psd", {psd::ErrorCode::InvalidHeader}, 1},
        {"multichannel8_bad_depth.psd", {psd::ErrorCode::InvalidHeader}, 1},
        {"cmyk8_bad_channels.psd", {psd::ErrorCode::InvalidHeader}, 1},
        {"cmyk8_missing_plane.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"unknown_mode.psd", {psd::ErrorCode::UnsupportedFeature}, 1},
        {"indexed8_bad_palette_length.psd", {psd::ErrorCode::Truncated}, 1},
        {"psb_bad_channel_length.psb",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"bad_resource_length.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"bad_rle.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
#if PSD_CORE_HAS_ZIP
        {"bad_zip_layer_stream.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"short_zip_layer.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"oversized_zip_layer.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"truncated_zip_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"corrupt_zip_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
        {"oversized_zip_composite.psd",
         {psd::ErrorCode::Truncated, psd::ErrorCode::Malformed}, 2},
#else
        // Without zlib the ZIP payload never reaches its validator: the read
        // stops at the unsupported feature first, for corrupt files too.
        {"bad_zip_layer_stream.psd", {psd::ErrorCode::UnsupportedFeature}, 1},
        {"short_zip_layer.psd", {psd::ErrorCode::UnsupportedFeature}, 1},
        {"oversized_zip_layer.psd", {psd::ErrorCode::UnsupportedFeature}, 1},
        {"truncated_zip_composite.psd", {psd::ErrorCode::UnsupportedFeature},
         1},
        {"corrupt_zip_composite.psd", {psd::ErrorCode::UnsupportedFeature}, 1},
        {"oversized_zip_composite.psd", {psd::ErrorCode::UnsupportedFeature},
         1},
#endif
    };
}

} // namespace

TEST_CASE("malformed_inputs_fail_cleanly", "[unit]") {
    // Every malformed fixture in one case, one generated run each, so a
    // regression names the file that now reads, fails differently, or loses
    // its message.
    const std::vector<MalformedCase> cases = malformedCases();
    const MalformedCase& testCase = GENERATE_REF(from_range(cases));
    INFO("fixture: " << testCase.file);

    const psd::Status status = requireFailure(testCase.file);
    const std::span<const psd::ErrorCode> allowed(testCase.allowed.data(),
                                                 testCase.allowedCount);
    const bool accepted = codeIsOneOf(status.code, allowed);
    if (!accepted) {
        FAIL_CHECK(std::string(testCase.file) + " returned " +
                   psd::errorCodeName(status.code) + ": " + status.message);
    }
    CHECK(accepted);
    CHECK(!status.message.empty());
}

TEST_CASE("oversized_document_hits_memory_budget", "[unit]") {
    psd::ReadOptions tight;
    tight.memoryBudget = 4096;
    const psd::Status status = requireFailure("huge_dims.psd", tight);
    CHECK(static_cast<int>(psd::ErrorCode::MemoryBudgetExceeded) ==
          static_cast<int>(status.code));
    // Without a caller budget the default still bounds the allocation; the
    // tiny file is then reported as truncated rather than allocating 900 MB.
    const psd::Status status2 = requireFailure("huge_dims.psd");
    const psd::ErrorCode allowed[] = {psd::ErrorCode::Truncated,
                                      psd::ErrorCode::MemoryBudgetExceeded};
    CHECK(codeIsOneOf(status2.code, allowed));
}

TEST_CASE("truncation_prefixes_never_crash", "[unit]") {
    const auto full = psdtest::readFixtureBytes("gray8_1x1.psd");
    REQUIRE(!full.empty());
    for (std::size_t length = 0; length < full.size(); ++length) {
        const auto result =
            psd::read(std::span<const std::byte>(full.data(), length));
        CHECK((result.ok() || !result.status().message.empty()));
    }

    const auto rich = psdtest::readFixtureBytes("resources.psd");
    REQUIRE(!rich.empty());
    for (std::size_t length = 0; length < rich.size(); length += 7) {
        const auto result =
            psd::read(std::span<const std::byte>(rich.data(), length));
        CHECK((result.ok() || !result.status().message.empty()));
    }
}

TEST_CASE("missing_file_is_io_error", "[unit]") {
    const auto path = psdtest::fixturePath("does-not-exist.psd");
    auto result = psd::read(path);
    CHECK(!result.ok());
    CHECK(static_cast<int>(psd::ErrorCode::IoError) ==
          static_cast<int>(result.status().code));
    CHECK(!result.status().message.empty());
}

TEST_CASE("diagnostic_offsets_are_populated", "[unit]") {
    psd::ReadOptions tight;
    tight.memoryBudget = 4096;
    auto result = psd::read(psdtest::fixturePath("huge_dims.psd"), tight);
    REQUIRE(!result.ok());
    CHECK(result.status().offset != 0U);
}
