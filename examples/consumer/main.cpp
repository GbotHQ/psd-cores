// SPDX-License-Identifier: BSD-2-Clause
//
// A minimal psd-core consumer. It is deliberately a normal application, not a
// test binary: it includes the public headers, links psd-core::psd-core, reads
// a document, inspects decoded samples, and reports what the build can do.
// tools/test-consumer.sh builds and runs it three ways (vendored snapshot,
// FetchContent, installed package) plus the no-zlib and shared variants.
#include <psd/psd.h>

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    }
}

std::uint8_t hexDigit(char c) {
    if (c >= '0' && c <= '9') {
        return static_cast<std::uint8_t>(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return static_cast<std::uint8_t>(c - 'a' + 10);
    }
    if (c >= 'A' && c <= 'F') {
        return static_cast<std::uint8_t>(c - 'A' + 10);
    }
    return 0;
}

std::vector<std::byte> fromHex(std::string_view text) {
    std::vector<std::byte> bytes;
    bytes.reserve(text.size() / 2);
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
        bytes.push_back(static_cast<std::byte>(
            (hexDigit(text[i]) << 4) | hexDigit(text[i + 1])));
    }
    return bytes;
}

/// A 1x1 RGB PSD v1 with a raw merged image of (10, 20, 30). Small enough to
/// build in code, so the consumer does not need a fixture file or a path into
/// the psd-core source tree.
std::vector<std::byte> rawDocument() {
    std::vector<std::byte> bytes;
    const auto u8 = [&bytes](std::uint8_t value) {
        bytes.push_back(static_cast<std::byte>(value));
    };
    const auto u16 = [&u8](std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value >> 8));
        u8(static_cast<std::uint8_t>(value & 0xFFU));
    };
    const auto u32 = [&u16](std::uint32_t value) {
        u16(static_cast<std::uint16_t>(value >> 16));
        u16(static_cast<std::uint16_t>(value & 0xFFFFU));
    };

    for (const char c : {'8', 'B', 'P', 'S'}) {
        u8(static_cast<std::uint8_t>(c));
    }
    u16(1);      // PSD v1
    for (int i = 0; i < 6; ++i) {
        u8(0);   // reserved
    }
    u16(3);      // channels
    u32(1);      // height
    u32(1);      // width
    u16(8);      // depth
    u16(3);      // RGB
    u32(0);      // color mode data
    u32(0);      // image resources
    u32(0);      // layer and mask info
    u16(0);      // raw composite
    u8(10);
    u8(20);
    u8(30);
    return bytes;
}

// tests/fixtures/zip_composite.psd: a 4x3 RGB document whose merged image is
// one zlib stream of solid (11, 22, 33) pixels. Copied here (150 bytes) so the
// consumer can prove the ZIP-compressed path without reading the library's
// test tree, which an installed package does not have.
constexpr std::string_view kZipCompositePsd =
    "384250530001000000000000000300000003000000040008000300000000000000"
    "5e3842494d0421000000000051000000010100000010007000730064002d007400"
    "6f006f006c007300200031002e00320036002e003000000010007000730064002d"
    "0074006f006f006c007300200031002e00320036002e0030000000010000000000"
    "0002789ce3e646003124a08804002d000319";

void readRawDocument() {
    const std::vector<std::byte> bytes = rawDocument();
    auto document = psd::read(std::span<const std::byte>(bytes));
    if (!document) {
        check(false, "raw document did not read: " +
                         std::string(psd::errorCodeName(document.status().code)) +
                         ": " + document.status().message);
        return;
    }
    const psd::Document& doc = document.value();
    check(doc.header.width == 1 && doc.header.height == 1,
          "raw document is 1x1");
    check(doc.header.depth == 8, "raw document is 8-bit");
    check(doc.header.mode() == psd::ColorMode::RGB, "raw document is RGB");
    check(doc.composite != nullptr, "raw document has a merged image");
    if (doc.composite == nullptr) {
        return;
    }
    const psd::Channel* red = doc.composite->find(0);
    const psd::Channel* green = doc.composite->find(1);
    const psd::Channel* blue = doc.composite->find(2);
    check(red != nullptr && green != nullptr && blue != nullptr,
          "raw document has R, G, and B planes");
    if (red == nullptr || green == nullptr || blue == nullptr) {
        return;
    }
    check(red->decoded() && green->decoded() && blue->decoded(),
          "raw composite planes are decoded");
    if (!red->decoded() || !green->decoded() || !blue->decoded()) {
        return;
    }
    check(red->data->sample8(0, 0) == 10, "red sample is 10");
    check(green->data->sample8(0, 0) == 20, "green sample is 20");
    check(blue->data->sample8(0, 0) == 30, "blue sample is 30");
    std::cout << "raw PSD: decoded 1x1 RGB (10,20,30)\n";
}

void readZipDocument() {
    const std::vector<std::byte> bytes = fromHex(kZipCompositePsd);
    auto document = psd::read(std::span<const std::byte>(bytes));
#if PSD_CONSUMER_HAS_ZIP
    if (!document) {
        check(false, "ZIP document did not read: " +
                         std::string(psd::errorCodeName(document.status().code)) +
                         ": " + document.status().message);
        return;
    }
    const psd::Document& doc = document.value();
    check(doc.composite != nullptr, "ZIP document has a merged image");
    if (doc.composite == nullptr) {
        return;
    }
    check(doc.composite->compression == 2, "merged image uses ZIP compression");
    const psd::Channel* red = doc.composite->find(0);
    const psd::Channel* green = doc.composite->find(1);
    const psd::Channel* blue = doc.composite->find(2);
    check(red != nullptr && green != nullptr && blue != nullptr,
          "ZIP document has R, G, and B planes");
    if (red == nullptr || green == nullptr || blue == nullptr) {
        return;
    }
    check(red->decoded() && green->decoded() && blue->decoded(),
          "ZIP composite planes are decoded");
    if (!red->decoded() || !green->decoded() || !blue->decoded()) {
        return;
    }
    check(red->data->sample8(3, 2) == 11, "ZIP red sample is 11");
    check(green->data->sample8(3, 2) == 22, "ZIP green sample is 22");
    check(blue->data->sample8(3, 2) == 33, "ZIP blue sample is 33");
    std::cout << "ZIP PSD: decoded 4x3 RGB (11,22,33)\n";
#else
    // A build without zlib must fail honestly and name the option that would
    // enable ZIP, not return an empty channel as if the decode succeeded.
    check(!document, "ZIP document must not read without zlib");
    if (document) {
        return;
    }
    check(document.status().code == psd::ErrorCode::UnsupportedFeature,
          "no-zlib ZIP failure is UnsupportedFeature (got " +
              std::string(psd::errorCodeName(document.status().code)) + ")");
    check(document.status().message.find("PSD_CORE_ENABLE_ZIP") !=
              std::string::npos,
          "no-zlib ZIP failure names PSD_CORE_ENABLE_ZIP");
    std::cout << "ZIP PSD: UnsupportedFeature (no zlib in this build), as "
                 "documented\n";
#endif
}

} // namespace

int main() {
    std::cout << "psd-core consumer: library " << psd::versionString()
              << ", ZIP " << (PSD_CONSUMER_HAS_ZIP ? "enabled" : "disabled")
              << "\n";
    check(std::string_view(psd::versionString()).empty() == false,
          "version string is not empty");
    readRawDocument();
    readZipDocument();
    if (failures != 0) {
        std::cerr << failures << " consumer check(s) failed\n";
        return 1;
    }
    std::cout << "consumer ok\n";
    return 0;
}
