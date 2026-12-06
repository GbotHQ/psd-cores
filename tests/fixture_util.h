// SPDX-License-Identifier: BSD-2-Clause
//
// Fixture loading and byte-buffer assertions for the Catch2 test suite.
//
// harness: Catch2 v3 (APPLESS). psd-core is a Qt-free library, so the tests are
// plain Catch2 binaries; the framework is linked PRIVATE from
// tests/CMakeLists.txt and is invisible to psd-core's consumers.
#pragma once

#include "psd/reader.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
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

/// Every top-level PSD/PSB fixture in tests/fixtures, sorted. Malformed
/// fixtures are included: the cases that use this skip the ones the reader is
/// supposed to reject, so the list is the directory, not a hand-kept subset.
[[nodiscard]] inline std::vector<std::string> fixtureNames() {
    std::vector<std::string> names;
    std::error_code error;
    for (std::filesystem::directory_iterator it(fixturePath(""), error), end;
         !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error)) {
            continue;
        }
        const std::string extension = it->path().extension().string();
        if (extension != ".psd" && extension != ".psb") {
            continue;
        }
        names.push_back(it->path().filename().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

/// Read a fixture and abort the current test case when the read fails. A
/// fixture that cannot be read is a broken precondition, not a result the case
/// can assert on, so this fails the case with the decoder's own message.
inline psd::Document requireDocument(const std::string& name,
                                     const psd::ReadOptions& options = {}) {
    auto result = psd::read(fixturePath(name), options);
    if (!result.ok()) {
        FAIL("read(" + name + ") failed: " +
             psd::errorCodeName(result.status().code) + ": " +
             result.status().message);
    }
    return std::move(result).value();
}

/// Read a fixture that must be rejected and return the reported status. An
/// accepted malformed fixture is the failure.
inline psd::Status requireFailure(const std::string& name,
                                  const psd::ReadOptions& options = {}) {
    auto result = psd::read(fixturePath(name), options);
    if (result.ok()) {
        FAIL("read(" + name + ") unexpectedly succeeded");
    }
    return result.status();
}

/// Describe the first difference between two byte buffers, or return an empty
/// string when they are equal. The samples psd-core exposes are the contract,
/// so a mismatch has to name the offset instead of only reporting "not equal".
[[nodiscard]] inline std::string
bytesMismatch(std::span<const std::byte> actual,
              std::span<const std::byte> expected) {
    if (actual.size() != expected.size()) {
        return "size is " + std::to_string(actual.size()) +
               " bytes, expected " + std::to_string(expected.size());
    }
    for (std::size_t index = 0; index < actual.size(); ++index) {
        if (actual[index] != expected[index]) {
            std::ostringstream message;
            message << "byte " << index << " is 0x" << std::hex
                    << std::setfill('0') << std::setw(2)
                    << static_cast<int>(
                           std::to_integer<std::uint8_t>(actual[index]))
                    << ", expected 0x" << std::setw(2)
                    << static_cast<int>(
                           std::to_integer<std::uint8_t>(expected[index]));
            return message.str();
        }
    }
    return {};
}

} // namespace psdtest

/// Assert that two byte buffers are identical. The failure message carries the
/// size or the offset of the first differing byte.
#define CHECK_BYTES_EQ(actual, expected)                                       \
    do {                                                                       \
        const std::string bytesMismatch__ =                                    \
            ::psdtest::bytesMismatch((actual), (expected));                    \
        INFO("byte mismatch: " << bytesMismatch__);                            \
        CHECK(bytesMismatch__.empty());                                        \
    } while (false)
