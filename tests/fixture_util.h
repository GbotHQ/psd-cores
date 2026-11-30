// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/reader.h"
#include "test_harness.h"

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace psdtest {

inline std::filesystem::path fixturePath(const std::string& name) {
    return std::filesystem::path(PSD_TEST_FIXTURES_DIR) / name;
}

inline std::vector<std::byte> readFixtureBytes(const std::string& name) {
    std::ifstream input(fixturePath(name), std::ios::binary | std::ios::ate);
    if (!input) {
        return {};
    }
    const auto size = static_cast<std::size_t>(input.tellg());
    input.seekg(0);
    std::vector<std::byte> bytes(size);
    if (size != 0U) {
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(size));
        if (!input) {
            return {};
        }
    }
    return bytes;
}

inline std::optional<psd::Document>
requireDocument(Context& ctx, const std::string& name,
                const psd::ReadOptions& options = {}) {
    auto result = psd::read(fixturePath(name), options);
    if (!result.ok()) {
        ctx.fail("read(" + name + ") failed: " +
                     psd::errorCodeName(result.status().code) + ": " +
                     result.status().message,
                 __FILE__, __LINE__);
        return std::nullopt;
    }
    return std::move(result).value();
}

inline std::optional<psd::Status>
requireFailure(Context& ctx, const std::string& name,
               const psd::ReadOptions& options = {}) {
    auto result = psd::read(fixturePath(name), options);
    if (result.ok()) {
        ctx.fail("read(" + name + ") unexpectedly succeeded", __FILE__,
                 __LINE__);
        return std::nullopt;
    }
    return result.status();
}

} // namespace psdtest
