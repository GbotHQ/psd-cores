// SPDX-License-Identifier: BSD-2-Clause
//
// Development read-time and memory report. Not installed and not part of the
// library API.
//
// It reads every path given (or every file listed by --corpus), then times N
// in-memory parses of each file and reports the minimum, median, and mean wall
// time, the decoded channel bytes, and the process peak RSS. Nothing asserts a
// timing threshold: the numbers are for a report, not a flaky gate.
#include "psd/psd.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <sys/resource.h>

namespace {

namespace fs = std::filesystem;

void usage() {
    std::fprintf(
        stderr,
        "usage: psd-core-bench [options] <file>...\n"
        "  --corpus FILE     read paths from the 'file' records of a fixture\n"
        "                    ground-truth file (for example ae_corpus.txt)\n"
        "  --fixture-dir DIR resolve --corpus paths against DIR\n"
        "  --iterations N    in-memory parses per file (default 100)\n"
        "  --budget-mb N     read budget in MiB (default 1024)\n"
        "  --structure-only  decode structure but no channel or composite data\n"
        "  --lazy            read structure, then decode every channel on\n"
        "                    demand one at a time (psd::Reader); reported time\n"
        "                    covers the structure read plus all decodes\n"
        "  --make-synthetic FILE\n"
        "                    write a generated RGB8 document to FILE and exit\n"
        "  --layers N        synthetic document layer count (default 24)\n"
        "  --size N          synthetic layer/canvas edge in pixels (default 1024)\n"
        "  --compression N   synthetic channel compression: 0 raw, 1 RLE, 2 ZIP\n"
        "                    (default 1; the data has long runs so RLE is small)\n"
        "  --json            one JSON object per file\n");
}

[[nodiscard]] bool hasPsdExtension(const fs::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char value) {
                       return static_cast<char>(std::tolower(value));
                   });
    return extension == ".psd" || extension == ".psb";
}

void collect(const fs::path& path, std::vector<fs::path>& out) {
    std::error_code error;
    if (fs::is_directory(path, error)) {
        for (fs::recursive_directory_iterator it(path, error), end;
             !error && it != end; it.increment(error)) {
            if (it->is_regular_file(error) && hasPsdExtension(it->path())) {
                out.push_back(it->path());
            }
        }
        return;
    }
    out.push_back(path);
}

[[nodiscard]] std::vector<std::byte> readFile(const fs::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return {};
    }
    const auto size = static_cast<std::size_t>(input.tellg());
    input.seekg(0);
    std::vector<std::byte> bytes(size);
    if (size != 0U) {
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(size));
    }
    return input ? bytes : std::vector<std::byte>{};
}

[[nodiscard]] std::uint64_t decodedBytes(const psd::Document& document) {
    std::uint64_t total = 0;
    std::vector<const std::vector<psd::Layer>*> pending{&document.layers};
    while (!pending.empty()) {
        const auto* layers = pending.back();
        pending.pop_back();
        for (const auto& layer : *layers) {
            for (const auto& channel : layer.channels) {
                if (channel.data != nullptr) {
                    total += channel.data->bytes.size();
                }
            }
            if (layer.groupSection.has_value()) {
                for (const auto& channel : layer.groupSection->channels) {
                    if (channel.data != nullptr) {
                        total += channel.data->bytes.size();
                    }
                }
            }
            if (!layer.children.empty()) {
                pending.push_back(&layer.children);
            }
        }
    }
    if (document.composite != nullptr) {
        for (const auto& channel : document.composite->channels) {
            if (channel.data != nullptr) {
                total += channel.data->bytes.size();
            }
        }
    }
    return total;
}

[[nodiscard]] std::size_t countLayers(const std::vector<psd::Layer>& layers) {
    std::size_t total = 0;
    for (const auto& layer : layers) {
        total += 1U + countLayers(layer.children);
    }
    return total;
}

[[nodiscard]] std::uint64_t peakRssKiB() {
    struct rusage usage {};
    if (getrusage(RUSAGE_SELF, &usage) != 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(usage.ru_maxrss);
}

/// Build a valid PSD in memory with `layers` RGB8 pixel layers and a matching
/// merged composite. The sample pattern has long equal runs so RLE/ZIP
/// compress it heavily and a lazy reader can show its residency advantage.
[[nodiscard]] psd::Result<void>
writeSynthetic(const fs::path& path, std::uint32_t size, std::uint32_t layers,
               std::uint16_t compression) {
    const auto plane = [size](std::uint32_t layerIndex,
                              std::uint16_t channelId) {
        auto data = std::make_shared<psd::ChannelData>();
        data->width = size;
        data->height = size;
        data->depth = 8;
        data->bytes.resize(static_cast<std::size_t>(size) * size);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const std::uint32_t value =
                    (x / 16U) + (y / 16U) + layerIndex * 37U +
                    static_cast<std::uint32_t>(channelId) * 11U;
                data->bytes[static_cast<std::size_t>(y) * size + x] =
                    static_cast<std::byte>(value & 0xFFU);
            }
        }
        return data;
    };
    const auto channel = [&](std::int16_t id, std::uint32_t layerIndex) {
        psd::Channel result;
        result.id = id;
        result.compression = compression;
        result.depth = 8;
        result.data = plane(layerIndex, static_cast<std::uint16_t>(id));
        return result;
    };

    psd::Document document;
    document.header.version = 1;
    document.header.channels = 3;
    document.header.width = size;
    document.header.height = size;
    document.header.depth = 8;
    document.header.colorMode =
        static_cast<std::uint16_t>(psd::ColorMode::RGB);

    auto composite = std::make_shared<psd::ImageData>();
    composite->compression = compression;
    for (std::int16_t id = 0; id < 3; ++id) {
        composite->channels.push_back(channel(id, 0));
    }
    document.composite = composite;

    for (std::uint32_t index = 0; index < layers; ++index) {
        psd::Layer layer;
        layer.psdId = 100 + static_cast<std::int32_t>(index);
        layer.name = "Bench " + std::to_string(index);
        layer.unicodeName = layer.name;
        layer.kind = psd::LayerKind::Pixel;
        layer.rect = psd::Rect{0, 0, static_cast<std::int32_t>(size),
                               static_cast<std::int32_t>(size)};
        for (std::int16_t id = 0; id < 3; ++id) {
            layer.channels.push_back(channel(id, index));
        }
        document.layers.push_back(std::move(layer));
    }

    psd::WriteOptions options;
    options.version = 1;
    options.writeComposite = true;
    return psd::write(document, options, path);
}

/// Decode every channel of a lazily read document one at a time and sum the
/// decoded bytes. Nothing is retained, so the peak is one plane (plus the
/// reader's source snapshot). A failure is reported, never ignored.
[[nodiscard]] psd::Result<std::uint64_t>
decodeAllLazy(const psd::Reader& reader) {
    std::uint64_t total = 0;
    std::vector<const psd::Layer*> pending;
    for (const auto& layer : reader.document().layers) {
        pending.push_back(&layer);
    }
    while (!pending.empty()) {
        const psd::Layer* layer = pending.back();
        pending.pop_back();
        for (const auto& channel : layer->channels) {
            auto decoded = reader.decodeChannel(channel);
            if (!decoded.ok()) {
                return psd::Result<std::uint64_t>(decoded.status());
            }
            total += decoded.value()->bytes.size();
        }
        if (layer->groupSection.has_value()) {
            for (const auto& channel : layer->groupSection->channels) {
                auto decoded = reader.decodeChannel(channel);
                if (!decoded.ok()) {
                    return psd::Result<std::uint64_t>(decoded.status());
                }
                total += decoded.value()->bytes.size();
            }
        }
        for (const auto& child : layer->children) {
            pending.push_back(&child);
        }
    }
    if (reader.document().composite != nullptr) {
        for (const auto& channel : reader.document().composite->channels) {
            auto decoded = reader.decodeCompositeChannel(channel.id);
            if (!decoded.ok()) {
                return psd::Result<std::uint64_t>(decoded.status());
            }
            total += decoded.value()->bytes.size();
        }
    }
    return psd::Result<std::uint64_t>(total);
}

[[nodiscard]] double milliseconds(
    std::chrono::steady_clock::duration duration) {
    return std::chrono::duration<double, std::milli>(duration).count();
}

} // namespace

int main(int argc, char** argv) {
    std::uint64_t iterations = 100;
    std::uint64_t budgetMb = 1024;
    bool structureOnly = false;
    bool lazy = false;
    bool json = false;
    fs::path corpus;
    fs::path fixtureDir;
    fs::path synthetic;
    std::uint32_t synthLayers = 24;
    std::uint32_t synthSize = 1024;
    std::uint32_t synthCompression = 1;
    std::vector<fs::path> inputs;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--help" || argument == "-h") {
            usage();
            return 0;
        }
        if (argument == "--json") {
            json = true;
            continue;
        }
        if (argument == "--structure-only") {
            structureOnly = true;
            continue;
        }
        if (argument == "--lazy") {
            lazy = true;
            continue;
        }
        if (argument == "--iterations" && index + 1 < argc) {
            iterations = std::strtoull(argv[++index], nullptr, 10);
            continue;
        }
        if (argument == "--budget-mb" && index + 1 < argc) {
            budgetMb = std::strtoull(argv[++index], nullptr, 10);
            continue;
        }
        if (argument == "--layers" && index + 1 < argc) {
            synthLayers = static_cast<std::uint32_t>(
                std::strtoul(argv[++index], nullptr, 10));
            continue;
        }
        if (argument == "--size" && index + 1 < argc) {
            synthSize = static_cast<std::uint32_t>(
                std::strtoul(argv[++index], nullptr, 10));
            continue;
        }
        if (argument == "--compression" && index + 1 < argc) {
            synthCompression = static_cast<std::uint32_t>(
                std::strtoul(argv[++index], nullptr, 10));
            continue;
        }
        if (argument == "--make-synthetic" && index + 1 < argc) {
            synthetic = argv[++index];
            continue;
        }
        if (argument == "--corpus" && index + 1 < argc) {
            corpus = argv[++index];
            continue;
        }
        if (argument == "--fixture-dir" && index + 1 < argc) {
            fixtureDir = argv[++index];
            continue;
        }
        inputs.emplace_back(argument);
    }
    if (!synthetic.empty()) {
        if (synthLayers == 0U || synthSize == 0U || synthCompression > 2U) {
            std::fprintf(stderr, "bench: invalid synthetic parameters\n");
            return 2;
        }
        const auto written = writeSynthetic(
            synthetic, synthSize, synthLayers,
            static_cast<std::uint16_t>(synthCompression));
        if (!written.ok()) {
            std::fprintf(stderr, "bench: cannot write %s: %s: %s\n",
                         synthetic.string().c_str(),
                         psd::errorCodeName(written.status().code),
                         written.status().message.c_str());
            return 1;
        }
        std::error_code sizeError;
        const auto size = fs::file_size(synthetic, sizeError);
        std::printf("wrote %s layers=%u size=%u compression=%u bytes=%llu\n",
                    synthetic.string().c_str(), synthLayers, synthSize,
                    synthCompression,
                    static_cast<unsigned long long>(sizeError ? 0U : size));
        return 0;
    }
    if (lazy && structureOnly) {
        std::fprintf(stderr,
                     "bench: --lazy and --structure-only are different "
                     "workloads; pass one\n");
        return 2;
    }
    if (!corpus.empty()) {
        std::ifstream listing(corpus);
        std::string line;
        while (std::getline(listing, line)) {
            if (line.rfind("file\t", 0) != 0) {
                continue;
            }
            const std::size_t tab = line.find('\t', 5);
            if (tab == std::string::npos) {
                continue;
            }
            std::string name = line.substr(5, tab - 5);
            if (fixtureDir.empty()) {
                inputs.emplace_back(name);
            } else {
                inputs.emplace_back(fixtureDir / name);
            }
        }
        if (inputs.empty()) {
            std::fprintf(stderr, "bench: no file records in %s\n",
                         corpus.string().c_str());
            return 2;
        }
    }
    if (inputs.empty()) {
        usage();
        return 2;
    }
    std::vector<fs::path> files;
    for (const auto& input : inputs) {
        collect(input, files);
    }
    if (files.empty()) {
        std::fprintf(stderr, "bench: no input files\n");
        return 2;
    }
    std::sort(files.begin(), files.end());
    if (iterations == 0U) {
        iterations = 1U;
    }

    psd::ReadOptions options;
    options.memoryBudget = budgetMb * 1024ULL * 1024ULL;
    options.decodeChannels = !structureOnly;
    options.decodeComposite = !structureOnly;
    options.lazyChannels = lazy;

    const std::uint64_t rssBefore = peakRssKiB();
    double totalMs = 0.0;
    std::uint64_t totalBytes = 0;
    std::uint64_t totalDecoded = 0;
    if (!json) {
        std::printf(
            "%-34s %9s %10s %8s %9s %9s %9s\n", "file", "bytes",
            "decoded", "layers", "min_ms", "med_ms", "mean_ms");
    }
    for (const auto& file : files) {
        const std::vector<std::byte> bytes = readFile(file);
        if (bytes.empty()) {
            std::fprintf(stderr, "bench: cannot read %s\n",
                         file.string().c_str());
            continue;
        }
        std::vector<double> times;
        times.reserve(static_cast<std::size_t>(iterations));
        std::size_t layers = 0;
        std::uint64_t decoded = 0;
        bool failed = false;
        for (std::uint64_t iteration = 0; iteration < iterations;
             ++iteration) {
            std::uint64_t iterationDecoded = 0;
            std::size_t iterationLayers = 0;
            const auto start = std::chrono::steady_clock::now();
            if (lazy) {
                auto opened = psd::Reader::open(
                    std::span<const std::byte>(bytes), options);
                if (!opened.ok()) {
                    std::fprintf(stderr, "bench: %s failed: %s: %s\n",
                                 file.string().c_str(),
                                 psd::errorCodeName(opened.status().code),
                                 opened.status().message.c_str());
                    failed = true;
                    break;
                }
                iterationLayers =
                    countLayers(opened.value().document().layers);
                auto lazyDecoded = decodeAllLazy(opened.value());
                if (!lazyDecoded.ok()) {
                    std::fprintf(stderr, "bench: %s lazy decode failed: %s: %s\n",
                                 file.string().c_str(),
                                 psd::errorCodeName(lazyDecoded.status().code),
                                 lazyDecoded.status().message.c_str());
                    failed = true;
                    break;
                }
                iterationDecoded = lazyDecoded.value();
            } else {
                auto result = psd::read(std::span<const std::byte>(bytes),
                                        options);
                if (!result.ok()) {
                    std::fprintf(stderr, "bench: %s failed: %s: %s\n",
                                 file.string().c_str(),
                                 psd::errorCodeName(result.status().code),
                                 result.status().message.c_str());
                    failed = true;
                    break;
                }
                if (iteration == 0U) {
                    iterationLayers = countLayers(result.value().layers);
                    iterationDecoded = decodedBytes(result.value());
                }
            }
            const auto end = std::chrono::steady_clock::now();
            times.push_back(milliseconds(end - start));
            if (iteration == 0U) {
                decoded = iterationDecoded;
                layers = iterationLayers;
            }
        }
        if (failed || times.empty()) {
            continue;
        }
        std::vector<double> sorted = times;
        std::sort(sorted.begin(), sorted.end());
        const double minimum = sorted.front();
        const double median = sorted[sorted.size() / 2U];
        double sum = 0.0;
        for (const double value : times) {
            sum += value;
        }
        const double mean = sum / static_cast<double>(times.size());
        totalMs += mean;
        totalBytes += bytes.size();
        totalDecoded += decoded;
        if (json) {
            std::printf(
                "{\"file\":\"%s\",\"bytes\":%zu,\"decoded_bytes\":%llu,"
                "\"layers\":%zu,\"iterations\":%llu,\"min_ms\":%.3f,"
                "\"median_ms\":%.3f,\"mean_ms\":%.3f}\n",
                file.string().c_str(), bytes.size(),
                static_cast<unsigned long long>(decoded), layers,
                static_cast<unsigned long long>(times.size()), minimum,
                median, mean);
        } else {
            std::printf("%-34s %9zu %10llu %8zu %9.3f %9.3f %9.3f\n",
                        file.filename().string().c_str(), bytes.size(),
                        static_cast<unsigned long long>(decoded), layers,
                        minimum, median, mean);
        }
    }

    if (!json) {
        std::printf(
            "summary files=%zu input_bytes=%llu decoded_bytes=%llu "
            "mean_total_ms=%.3f peak_rss_kib=%llu (before=%llu) "
            "budget_mb=%llu %s\n",
            files.size(), static_cast<unsigned long long>(totalBytes),
            static_cast<unsigned long long>(totalDecoded), totalMs,
            static_cast<unsigned long long>(peakRssKiB()),
            static_cast<unsigned long long>(rssBefore),
            static_cast<unsigned long long>(budgetMb),
            structureOnly ? "structure-only"
                          : (lazy ? "lazy" : "full-decode"));
    }
    return 0;
}
