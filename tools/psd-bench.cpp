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

[[nodiscard]] std::uint64_t peakRssKiB() {
    struct rusage usage {};
    if (getrusage(RUSAGE_SELF, &usage) != 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(usage.ru_maxrss);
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
    bool json = false;
    fs::path corpus;
    fs::path fixtureDir;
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
        if (argument == "--iterations" && index + 1 < argc) {
            iterations = std::strtoull(argv[++index], nullptr, 10);
            continue;
        }
        if (argument == "--budget-mb" && index + 1 < argc) {
            budgetMb = std::strtoull(argv[++index], nullptr, 10);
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
            const auto start = std::chrono::steady_clock::now();
            auto result = psd::read(std::span<const std::byte>(bytes), options);
            const auto end = std::chrono::steady_clock::now();
            if (!result.ok()) {
                std::fprintf(stderr, "bench: %s failed: %s: %s\n",
                             file.string().c_str(),
                             psd::errorCodeName(result.status().code),
                             result.status().message.c_str());
                failed = true;
                break;
            }
            times.push_back(milliseconds(end - start));
            if (iteration == 0U) {
                const psd::Document& document = result.value();
                decoded = decodedBytes(document);
                const auto countLayers = [](const std::vector<psd::Layer>& list,
                                            auto&& self) -> std::size_t {
                    std::size_t total = 0;
                    for (const auto& layer : list) {
                        total += 1U + self(layer.children, self);
                    }
                    return total;
                };
                layers = countLayers(document.layers, countLayers);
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
            structureOnly ? "structure-only" : "full-decode");
    }
    return 0;
}
