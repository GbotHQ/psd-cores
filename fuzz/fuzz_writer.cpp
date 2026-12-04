// SPDX-License-Identifier: BSD-2-Clause
//
// libFuzzer writer target. Inputs are documents accepted by the reader; the
// target exercises the writer option matrix (PSD/PSB, preserved/dropped
// unknown blocks, composite on/off) and asserts that every successful write
// parses back to the same model and every failed write emits no bytes.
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

void expectWrite(const psd::Document& document,
                 const psd::WriteOptions& options) {
    std::ostringstream output(std::ios::out | std::ios::binary);
    psd::Diagnostics diagnostics;
    const auto result = psd::write(document, options, output, &diagnostics);
    if (!result.ok()) {
        if (!output.str().empty()) {
            std::fprintf(stderr,
                         "psd fuzz invariant failed: failed write touched the "
                         "output stream (version %u, preserveUnknown %d)\n",
                         options.version, options.preserveUnknown ? 1 : 0);
            std::abort();
        }
        return;
    }
    const std::string encoded = output.str();
    if (encoded.empty()) {
        std::fprintf(stderr, "psd fuzz invariant failed: successful write "
                             "produced no bytes\n");
        std::abort();
    }
    psdfuzz::requireRoundTrip(
        document,
        std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(encoded.data()),
            encoded.size()),
        options);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                                     std::size_t size) {
    if (size == 0U) {
        return 0;
    }
    const std::span<const std::byte> bytes(
        reinterpret_cast<const std::byte*>(data), size);
    auto read = psd::read(bytes, psdfuzz::readOptions());
    if (!read.ok()) {
        return 0;
    }
    const psd::Document& document = read.value();

    psd::WriteOptions roundTrip;
    roundTrip.version = document.header.version;
    roundTrip.preserveUnknown = true;
    roundTrip.writeComposite = document.composite != nullptr;
    expectWrite(document, roundTrip);

    // The opposite container format, unknown blocks dropped, no composite.
    // This can legitimately fail (for example PSD dimensions above 30000), but
    // must fail cleanly.
    psd::WriteOptions converted;
    converted.version =
        document.header.version == 1U ? std::uint16_t{2} : std::uint16_t{1};
    converted.preserveUnknown = false;
    converted.writeComposite = false;
    expectWrite(document, converted);

    // An implicit depth change is rejected; it must fail without output.
    psd::WriteOptions depthChange;
    depthChange.version = document.header.version;
    depthChange.writeComposite = false;
    depthChange.depth =
        document.header.depth == 8U ? std::uint16_t{16} : std::uint16_t{8};
    std::ostringstream rejected(std::ios::out | std::ios::binary);
    psd::Diagnostics diagnostics;
    const auto rejectedResult =
        psd::write(document, depthChange, rejected, &diagnostics);
    if (rejectedResult.ok() || !rejected.str().empty()) {
        std::fprintf(stderr, "psd fuzz invariant failed: depth conversion did "
                             "not fail cleanly\n");
        std::abort();
    }
    return 0;
}
