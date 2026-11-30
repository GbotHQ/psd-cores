// SPDX-License-Identifier: BSD-2-Clause
#include "psd/psd.h"
#include "test_harness.h"

#include <filesystem>
#include <sstream>
#include <string>

PSD_TEST(writer_reports_not_implemented) {
    psd::Document document;
    document.header.width = 1;
    document.header.height = 1;
    document.header.channels = 1;
    document.header.colorMode =
        static_cast<std::uint16_t>(psd::ColorMode::Grayscale);

    psd::WriteOptions options;
    std::ostringstream output;
    auto result = psd::write(document, options, output);
    CHECK(ctx, !result.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::NotImplemented),
             static_cast<int>(result.status().code));
    CHECK(ctx, !result.status().message.empty());
    CHECK_EQ(ctx, output.str().size(), 0U);

    const std::filesystem::path path =
        std::filesystem::current_path() / "psd-core-writer-must-not-create.psd";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    auto pathResult = psd::write(document, options, path);
    CHECK(ctx, !pathResult.ok());
    CHECK_EQ(ctx, static_cast<int>(psd::ErrorCode::NotImplemented),
             static_cast<int>(pathResult.status().code));
    CHECK(ctx, !std::filesystem::exists(path));
}
