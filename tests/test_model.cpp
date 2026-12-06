// SPDX-License-Identifier: BSD-2-Clause
//
// harness: Catch2 v3 (APPLESS) — psd-core is a Qt-free library, so the
// cases are plain functions in one process: no event loop, no window.
#include "fixture_util.h"
#include "psd/psd.h"

#include <array>
#include <cstdint>
#include <string>

TEST_CASE("model_primitives", "[unit]") {
    psd::Rect rect{2, 3, 6, 9};
    CHECK(rect.width() == 6);
    CHECK(rect.height() == 4);
    CHECK(!rect.empty());
    psd::Rect empty{5, 5, 5, 5};
    CHECK(empty.empty());

    psd::Header header;
    header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::RGB);
    CHECK(header.colorChannels() == 3);
    header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::Grayscale);
    CHECK(header.colorChannels() == 1);
    header.colorMode = static_cast<std::uint16_t>(psd::ColorMode::CMYK);
    CHECK(header.colorChannels() == 4);

    CHECK(std::string("norm") ==
          psd::fourccToString(std::array<char, 4>{'n', 'o', 'r', 'm'}));
    // The version macro in include/psd/version.h and the CMake project version
    // are bumped together; PSD_TEST_EXPECTED_VERSION comes from CMake so a
    // mismatch fails the suite instead of shipping.
    CHECK(std::string(PSD_TEST_EXPECTED_VERSION) ==
          std::string(psd::versionString()));
    CHECK(std::string("truncated") ==
          std::string(psd::errorCodeName(psd::ErrorCode::Truncated)));
}

TEST_CASE("result_and_diagnostics", "[unit]") {
    auto failure = psd::read(std::span<const std::byte>());
    CHECK(!failure.ok());
    CHECK(static_cast<int>(psd::ErrorCode::Truncated) ==
          static_cast<int>(failure.status().code));
    CHECK(!failure.status().message.empty());

    psd::Diagnostics diagnostics;
    CHECK(diagnostics.empty());
    diagnostics.add(psd::Severity::Warning,
                    psd::DiagnosticCode::UnsupportedCompression, "zip");
    diagnostics.add(psd::Severity::Info, psd::DiagnosticCode::None, "note");
    CHECK(diagnostics.size() == 2U);
    CHECK(diagnostics.count(psd::Severity::Warning) == 1U);
    CHECK(diagnostics.count(psd::DiagnosticCode::UnsupportedCompression) ==
          1U);
    CHECK(!diagnostics.hasErrors());
}

TEST_CASE("diagnostics_are_bounded", "[unit]") {
    psd::Diagnostics diagnostics;
    const std::string longText(2048, 'x');
    constexpr std::size_t kAdded = psd::Diagnostics::kMaxItems + 500U;
    for (std::size_t index = 0; index < kAdded; ++index) {
        diagnostics.add(psd::Severity::Warning,
                        psd::DiagnosticCode::MalformedBlock, longText, index,
                        longText);
    }
    CHECK(diagnostics.size() == psd::Diagnostics::kMaxItems);
    CHECK(diagnostics.suppressed() == kAdded - psd::Diagnostics::kMaxItems);
    REQUIRE(!diagnostics.items().empty());
    const psd::Diagnostic& first = diagnostics.items().front();
    CHECK(first.message.size() <=
          psd::Diagnostics::kMaxMessageBytes + 3U);
    CHECK(first.layerPath.size() <=
          psd::Diagnostics::kMaxLayerPathBytes + 3U);
    CHECK(first.message.ends_with("..."));
    CHECK(first.layerPath.ends_with("..."));
}
