// SPDX-License-Identifier: BSD-2-Clause
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <cstdint>
#include <string>

using psdtest::requireDocument;

PSD_TEST(model_primitives) {
    psd::Rect rect{2, 3, 6, 9};
    CHECK_EQ(ctx, rect.width(), 6);
    CHECK_EQ(ctx, rect.height(), 4);
    CHECK(ctx, !rect.empty());
    psd::Rect empty{5, 5, 5, 5};
    CHECK(ctx, empty.empty());

    psd::Header header;
    header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::RGB);
    CHECK_EQ(ctx, header.colorChannels(), 3);
    header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::Grayscale);
    CHECK_EQ(ctx, header.colorChannels(), 1);
    header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::CMYK);
    CHECK_EQ(ctx, header.colorChannels(), 4);

    CHECK_EQ(ctx, std::string("norm"),
             psd::fourccToString(std::array<char, 4>{'n', 'o', 'r', 'm'}));
    // The version macro in include/psd/version.h and the CMake project version
    // are bumped together; PSD_TEST_EXPECTED_VERSION comes from CMake so a
    // mismatch fails the suite instead of shipping.
    CHECK_EQ(ctx, std::string(PSD_TEST_EXPECTED_VERSION),
             std::string(psd::versionString()));
    CHECK_EQ(ctx, std::string("truncated"),
             std::string(psd::errorCodeName(psd::ErrorCode::Truncated)));
}

PSD_TEST(result_and_diagnostics) {
    auto failure = psd::read(std::span<const std::byte>());
    CHECK(ctx, !failure.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::Truncated),
             static_cast<int>(failure.status().code));
    CHECK(ctx, !failure.status().message.empty());

    psd::Diagnostics diagnostics;
    CHECK(ctx, diagnostics.empty());
    diagnostics.add(psd::Severity::Warning,
                    psd::DiagnosticCode::UnsupportedCompression, "zip");
    diagnostics.add(psd::Severity::Info, psd::DiagnosticCode::None, "note");
    CHECK_EQ(ctx, diagnostics.size(), 2U);
    CHECK_EQ(ctx, diagnostics.count(psd::Severity::Warning), 1U);
    CHECK_EQ(ctx,
             diagnostics.count(psd::DiagnosticCode::UnsupportedCompression),
             1U);
    CHECK(ctx, !diagnostics.hasErrors());
}

PSD_TEST(diagnostics_are_bounded) {
    psd::Diagnostics diagnostics;
    const std::string longText(2048, 'x');
    constexpr std::size_t kAdded = psd::Diagnostics::kMaxItems + 500U;
    for (std::size_t index = 0; index < kAdded; ++index) {
        diagnostics.add(psd::Severity::Warning,
                        psd::DiagnosticCode::MalformedBlock, longText, index,
                        longText);
    }
    CHECK_EQ(ctx, diagnostics.size(), psd::Diagnostics::kMaxItems);
    CHECK_EQ(ctx, diagnostics.suppressed(),
             kAdded - psd::Diagnostics::kMaxItems);
    REQUIRE(ctx, !diagnostics.items().empty());
    const psd::Diagnostic& first = diagnostics.items().front();
    CHECK(ctx, first.message.size() <=
                   psd::Diagnostics::kMaxMessageBytes + 3U);
    CHECK(ctx, first.layerPath.size() <=
                   psd::Diagnostics::kMaxLayerPathBytes + 3U);
    CHECK(ctx, first.message.ends_with("..."));
    CHECK(ctx, first.layerPath.ends_with("..."));
}
