// SPDX-License-Identifier: BSD-2-Clause
//
// Write/read round-trip assertions shared by the libFuzzer targets. Any
// divergence here is a library bug: the writer claimed success and produced
// bytes that either do not parse or do not preserve the model the writer
// promises to preserve.
#pragma once

#include "fuzz/fuzz_model.h"
#include "psd/psd.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <sstream>
#include <string>

namespace psdfuzz {

inline constexpr std::uint64_t kFuzzMemoryBudget = 64ULL * 1024ULL * 1024ULL;

[[nodiscard]] inline psd::ReadOptions readOptions(
    std::uint64_t budget = kFuzzMemoryBudget) {
    psd::ReadOptions options;
    options.memoryBudget = budget;
    return options;
}

[[noreturn]] inline void dumpMismatch(const char* context,
                                      const psd::Document& original,
                                      const Digest& expected,
                                      const Digest& actual) {
    std::fprintf(
        stderr,
        "psd fuzz invariant failed (%s): header=%llu/%llu body=%llu/%llu "
        "layers=%llu/%llu composite=%llu/%llu resources=%llu/%llu "
        "global=%llu/%llu layerCount=%zu/%zu maxDepth=%zu/%zu\n",
        context,
        static_cast<unsigned long long>(expected.header),
        static_cast<unsigned long long>(actual.header),
        static_cast<unsigned long long>(expected.body),
        static_cast<unsigned long long>(actual.body),
        static_cast<unsigned long long>(expected.layers),
        static_cast<unsigned long long>(actual.layers),
        static_cast<unsigned long long>(expected.composite),
        static_cast<unsigned long long>(actual.composite),
        static_cast<unsigned long long>(expected.resources),
        static_cast<unsigned long long>(actual.resources),
        static_cast<unsigned long long>(expected.globalTags),
        static_cast<unsigned long long>(actual.globalTags),
        expected.layerCount, actual.layerCount, expected.maxDepth,
        actual.maxDepth);
    std::fprintf(stderr, "  original header %ux%u depth %u mode %u channels %u\n",
                 original.header.width, original.header.height,
                 original.header.depth, original.header.colorMode,
                 original.header.channels);
    std::abort();
}

/// Parse `encoded` and assert that it preserves the model the writer was asked
/// to serialize. `writeOptions` must be the options used to produce `encoded`.
inline void requireRoundTrip(const psd::Document& original,
                             std::span<const std::byte> encoded,
                             const psd::WriteOptions& writeOptions) {
    auto reread = psd::read(encoded, readOptions());
    if (!reread.ok()) {
        std::fprintf(stderr,
                     "psd fuzz invariant failed: writer output does not read "
                     "back (%s: %s)\n",
                     psd::errorCodeName(reread.status().code),
                     reread.status().message.c_str());
        std::abort();
    }
    const psd::Document& result = reread.value();
    if (result.header.version != writeOptions.version) {
        std::fprintf(stderr, "psd fuzz invariant failed: output version %u, "
                             "expected %u\n",
                     result.header.version, writeOptions.version);
        std::abort();
    }
    if (result.header.width != original.header.width ||
        result.header.height != original.header.height ||
        result.header.depth != original.header.depth ||
        result.header.colorMode != original.header.colorMode ||
        result.header.channels != original.header.channels) {
        std::fprintf(stderr, "psd fuzz invariant failed: header changed on "
                             "round-trip\n");
        std::abort();
    }

    const DigestOptions digestOptions{writeOptions.preserveUnknown};
    const Digest expected = digestDocument(original, digestOptions);
    const Digest actual = digestDocument(result, digestOptions);

    if (expected.header != actual.header || expected.body != actual.body ||
        expected.layers != actual.layers ||
        expected.resources != actual.resources ||
        expected.globalTags != actual.globalTags ||
        expected.layerCount != actual.layerCount ||
        expected.maxDepth != actual.maxDepth ||
        expected.decodedChannels != actual.decodedChannels ||
        expected.decodedBytes != actual.decodedBytes) {
        dumpMismatch("model", original, expected, actual);
    }
    if (writeOptions.writeComposite) {
        if (!expected.hasComposite || !actual.hasComposite ||
            expected.composite != actual.composite ||
            expected.compositeChannels != actual.compositeChannels) {
            dumpMismatch("composite", original, expected, actual);
        }
    }
}

} // namespace psdfuzz
