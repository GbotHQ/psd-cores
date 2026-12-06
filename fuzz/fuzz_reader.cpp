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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace {

[[noreturn]] void abortLazy(const char* detail) {
    std::fprintf(stderr, "psd fuzz invariant failed: lazy decode %s\n",
                 detail);
    std::abort();
}

void requireSameChannel(const psd::Reader& reader, const psd::Channel& eager,
                        const psd::Channel& lazy) {
    if (eager.id != lazy.id || eager.compression != lazy.compression ||
        eager.depth != lazy.depth || eager.dataLength != lazy.dataLength ||
        eager.dataOffset != lazy.dataOffset) {
        abortLazy("changed channel metadata");
    }
    auto decoded = reader.decodeChannel(lazy);
    if (eager.data == nullptr) {
        if (decoded.ok()) {
            abortLazy("decoded a channel the eager read left undecoded");
        }
        return;
    }
    if (!decoded.ok()) {
        abortLazy("refused a channel the eager read decoded");
    }
    if (decoded.value()->width != eager.data->width ||
        decoded.value()->height != eager.data->height ||
        decoded.value()->depth != eager.data->depth ||
        decoded.value()->bytes != eager.data->bytes) {
        abortLazy("produced bytes or dimensions that differ from eager decode");
    }
}

void requireSameLayers(const psd::Reader& reader,
                       const std::vector<psd::Layer>& eagerLayers,
                       const std::vector<psd::Layer>& lazyLayers) {
    if (eagerLayers.size() != lazyLayers.size()) {
        abortLazy("changed the layer tree");
    }
    for (std::size_t index = 0; index < eagerLayers.size(); ++index) {
        const psd::Layer& eager = eagerLayers[index];
        const psd::Layer& lazy = lazyLayers[index];
        if (eager.psdId != lazy.psdId || eager.serializedIndex !=
                                             lazy.serializedIndex ||
            eager.channels.size() != lazy.channels.size()) {
            abortLazy("changed a layer record");
        }
        for (std::size_t channel = 0; channel < eager.channels.size();
             ++channel) {
            requireSameChannel(reader, eager.channels[channel],
                               lazy.channels[channel]);
        }
        if (eager.groupSection.has_value() !=
            lazy.groupSection.has_value()) {
            abortLazy("changed a group section");
        }
        if (eager.groupSection.has_value()) {
            const auto& eagerChannels = eager.groupSection->channels;
            const auto& lazyChannels = lazy.groupSection->channels;
            if (eagerChannels.size() != lazyChannels.size()) {
                abortLazy("changed a group section's channels");
            }
            for (std::size_t channel = 0; channel < eagerChannels.size();
                 ++channel) {
                requireSameChannel(reader, eagerChannels[channel],
                                   lazyChannels[channel]);
            }
        }
        requireSameLayers(reader, eager.children, lazy.children);
    }
}

void requireLazyMatches(std::span<const std::byte> bytes,
                        const psd::Document& eager) {
    psd::ReadOptions options = psdfuzz::readOptions();
    options.lazyChannels = true;
    auto opened = psd::Reader::open(bytes, options);
    if (!opened.ok()) {
        abortLazy("could not parse a document the eager read accepted");
    }
    const psd::Reader& reader = opened.value();
    const psd::Document& lazy = reader.document();
    if (lazy.header.version != eager.header.version ||
        lazy.header.width != eager.header.width ||
        lazy.header.height != eager.header.height ||
        lazy.header.depth != eager.header.depth ||
        lazy.header.colorMode != eager.header.colorMode ||
        lazy.header.channels != eager.header.channels) {
        abortLazy("changed the header");
    }
    requireSameLayers(reader, eager.layers, lazy.layers);
    if ((eager.composite == nullptr) != (lazy.composite == nullptr)) {
        abortLazy("changed whether a composite exists");
    }
    if (eager.composite != nullptr && lazy.composite != nullptr) {
        if (eager.composite->channels.size() !=
            lazy.composite->channels.size()) {
            abortLazy("changed the composite channel list");
        }
        // A ZIP merged image is one deflate stream; decoding every plane
        // would inflate it once per plane. A few planes exercise the shared
        // table/stream logic; the unit tests cover every plane of the corpus.
        const std::size_t count =
            std::min<std::size_t>(eager.composite->channels.size(), 4U);
        for (std::size_t index = 0; index < count; ++index) {
            const psd::Channel& eagerChannel =
                eager.composite->channels[index];
            const psd::Channel& lazyChannel = lazy.composite->channels[index];
            if (eagerChannel.id != lazyChannel.id) {
                abortLazy("changed a composite channel id");
            }
            auto decoded = reader.decodeCompositeChannel(lazyChannel.id);
            if (eagerChannel.data == nullptr) {
                if (decoded.ok()) {
                    abortLazy("decoded an undecoded composite channel");
                }
                continue;
            }
            if (!decoded.ok()) {
                abortLazy("refused a decoded composite channel");
            }
            if (decoded.value()->width != eagerChannel.data->width ||
                decoded.value()->height != eagerChannel.data->height ||
                decoded.value()->depth != eagerChannel.data->depth ||
                decoded.value()->bytes != eagerChannel.data->bytes) {
                abortLazy("composite bytes differ from eager decode");
            }
        }
    }
}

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

    // The lazy path must produce the same pixels from the same file, and it
    // must refuse exactly the channels the eager path left undecoded.
    requireLazyMatches(bytes, document);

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
