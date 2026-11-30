// SPDX-License-Identifier: BSD-2-Clause
//
// Development corpus checker. Reads every PSD/PSB path given on the command
// line (directories are walked recursively), prints one row per file, and
// optionally writes each readable document back to memory and checks that the
// re-read document preserves the model digest.
//
// This tool is not installed and is not part of the library API.
#include "fuzz/fuzz_model.h"
#include "psd/psd.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

void usage() {
    std::fprintf(
        stderr,
        "usage: psd-core-validate [options] <file-or-directory>...\n"
        "  --budget-mb N   read budget in MiB (default 1024)\n"
        "  --roundtrip     write readable documents back and compare digests\n"
        "  --require-all   exit non-zero on the first unreadable input\n");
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
        if (error) {
            std::fprintf(stderr, "warning: cannot walk %s: %s\n",
                         path.string().c_str(), error.message().c_str());
        }
        return;
    }
    if (fs::is_regular_file(path, error)) {
        out.push_back(path);
        return;
    }
    std::fprintf(stderr, "warning: ignoring %s (not a file or directory)\n",
                 path.string().c_str());
}

[[nodiscard]] std::string writeDocument(const psd::Document& document,
                                        std::uint16_t version) {
    psd::WriteOptions options;
    options.version = version;
    options.writeComposite = document.composite != nullptr;
    std::ostringstream output(std::ios::out | std::ios::binary);
    psd::Diagnostics diagnostics;
    const auto result = psd::write(document, options, output, &diagnostics);
    if (!result.ok()) {
        return std::string("unsupported:") +
               psd::errorCodeName(result.status().code);
    }
    return output.str();
}

} // namespace

int main(int argc, char** argv) {
    std::uint64_t budgetMb = 1024;
    bool roundtrip = false;
    bool requireAll = false;
    std::vector<fs::path> inputs;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--help" || argument == "-h") {
            usage();
            return 0;
        }
        if (argument == "--roundtrip") {
            roundtrip = true;
            continue;
        }
        if (argument == "--require-all") {
            requireAll = true;
            continue;
        }
        if (argument == "--budget-mb") {
            if (index + 1 >= argc) {
                usage();
                return 2;
            }
            budgetMb = std::strtoull(argv[++index], nullptr, 10);
            continue;
        }
        inputs.emplace_back(argument);
    }
    if (inputs.empty()) {
        usage();
        return 2;
    }

    std::vector<fs::path> files;
    for (const auto& input : inputs) {
        collect(input, files);
    }
    std::sort(files.begin(), files.end());

    psd::ReadOptions readOptions;
    readOptions.memoryBudget = budgetMb * 1024ULL * 1024ULL;

    std::size_t readable = 0;
    std::size_t unreadable = 0;
    std::size_t roundtripped = 0;
    std::size_t roundtripUnsupported = 0;
    std::size_t roundtripMismatch = 0;

    for (const auto& file : files) {
        auto result = psd::read(file, readOptions);
        if (!result.ok()) {
            ++unreadable;
            std::printf("FAIL\t%s\t%s\t%s\n", file.string().c_str(),
                        psd::errorCodeName(result.status().code),
                        result.status().message.c_str());
            if (requireAll) {
                return 1;
            }
            continue;
        }
        ++readable;
        const psd::Document& document = result.value();
        const psdfuzz::Digest digest = psdfuzz::digestDocument(document);
        std::printf("ok\t%s\t%ux%u d%u m%u\tlayers=%zu depth=%zu "
                    "channels=%zu bytes=%zu diags=%zu",
                    file.string().c_str(), document.header.width,
                    document.header.height, document.header.depth,
                    document.header.colorMode, digest.layerCount,
                    digest.maxDepth, digest.decodedChannels,
                    digest.decodedBytes, document.diagnostics.size());

        if (roundtrip) {
            const std::string encoded =
                writeDocument(document, document.header.version);
            if (encoded.rfind("unsupported:", 0) == 0) {
                ++roundtripUnsupported;
                std::printf("\troundtrip=%s", encoded.c_str());
            } else {
                const auto reread = psd::read(
                    std::span<const std::byte>(
                        reinterpret_cast<const std::byte*>(encoded.data()),
                        encoded.size()),
                    readOptions);
                if (!reread.ok()) {
                    ++roundtripMismatch;
                    std::printf("\troundtrip=READ-FAILED:%s",
                                psd::errorCodeName(reread.status().code));
                } else {
                    const psdfuzz::Digest other =
                        psdfuzz::digestDocument(reread.value());
                    const bool same =
                        digest.header == other.header &&
                        digest.body == other.body &&
                        digest.layers == other.layers &&
                        digest.composite == other.composite &&
                        digest.resources == other.resources &&
                        digest.globalTags == other.globalTags &&
                        digest.layerCount == other.layerCount &&
                        digest.maxDepth == other.maxDepth &&
                        digest.decodedChannels == other.decodedChannels &&
                        digest.decodedBytes == other.decodedBytes &&
                        digest.compositeChannels == other.compositeChannels &&
                        digest.hasComposite == other.hasComposite;
                    if (same) {
                        ++roundtripped;
                        std::printf("\troundtrip=ok");
                    } else {
                        ++roundtripMismatch;
                        std::printf(
                            "\troundtrip=MISMATCH layers=%llu/%llu "
                            "bytes=%zu/%zu",
                            static_cast<unsigned long long>(
                                digest.layers),
                            static_cast<unsigned long long>(other.layers),
                            digest.decodedBytes, other.decodedBytes);
                    }
                }
            }
        }
        std::printf("\n");
    }

    std::printf("summary\tfiles=%zu readable=%zu unreadable=%zu", files.size(),
                readable, unreadable);
    if (roundtrip) {
        std::printf(" roundtrip_ok=%zu unsupported=%zu mismatch=%zu",
                    roundtripped, roundtripUnsupported, roundtripMismatch);
    }
    std::printf("\n");
    return (unreadable == 0U && roundtripMismatch == 0U) ? 0 : 1;
}
