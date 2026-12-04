// SPDX-License-Identifier: BSD-2-Clause
//
// libFuzzer reader target.
//
// Every input is parsed under three option sets (full decode, structure only,
// and a 4 KiB memory budget) and, when the full parse succeeds, written back
// and re-read. The public contract is: no crash, no hang, no unbounded
// allocation, and successful writer output is always parseable and preserves
// the model the writer claims to preserve.
#include "fuzz/fuzz_roundtrip.h"
#include "psd/psd.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <sstream>
#include <string>

namespace {

void exercise(const std::span<const std::byte> bytes) {
    auto full = psd::read(bytes, psdfuzz::readOptions());
    auto structureOnly = psd::read(bytes, [] {
        psd::ReadOptions options = psdfuzz::readOptions();
        options.decodeChannels = false;
        options.decodeComposite = false;
        return options;
    }());
    auto tight = psd::read(bytes, psdfuzz::readOptions(4096));

    (void)structureOnly;
    (void)tight;
    if (!full.ok()) {
        return;
    }

    const psd::Document& document = full.value();
    if (psdfuzz::digestDocument(document).maxDepth > psd::kMaxLayerDepth) {
        std::fprintf(stderr,
                     "psd fuzz invariant failed: decoded layer depth exceeds "
                     "kMaxLayerDepth\n");
        std::abort();
    }

    psd::WriteOptions options;
    options.version = document.header.version;
    options.writeComposite = document.composite != nullptr;
    std::ostringstream output(std::ios::out | std::ios::binary);
    psd::Diagnostics diagnostics;
    const auto written = psd::write(document, options, output, &diagnostics);
    if (!written.ok()) {
        if (!output.str().empty()) {
            std::fprintf(stderr,
                         "psd fuzz invariant failed: failed write touched the "
                         "output stream\n");
            std::abort();
        }
        return;
    }

    const std::string encoded = output.str();
    psdfuzz::requireRoundTrip(
        document,
        std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(encoded.data()),
            encoded.size()),
        options);

    // A depth change without SampleConversion::Rescale is a documented
    // failure; a failed write must never emit bytes.
    psd::WriteOptions unsupported = options;
    unsupported.depth =
        document.header.depth == 8U ? std::uint16_t{16} : std::uint16_t{8};
    std::ostringstream rejected(std::ios::out | std::ios::binary);
    const auto rejectedResult =
        psd::write(document, unsupported, rejected, &diagnostics);
    if (rejectedResult.ok() || !rejected.str().empty()) {
        std::fprintf(stderr,
                     "psd fuzz invariant failed: unsupported depth write did "
                     "not fail cleanly\n");
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                     std::size_t size) {
    if (size == 0U) {
        return 0;
    }
    exercise(std::span<const std::byte>(
        reinterpret_cast<const std::byte*>(data), size));
    return 0;
}
