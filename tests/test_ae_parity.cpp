// SPDX-License-Identifier: BSD-2-Clause
//
// No-regression corpus for the files AnimeEffects' loader accepts.
//
// AnimeEffects imports PSD version 1, RGB, 8-bit documents with raw or RLE
// channels, layered, flattened, or masked (see
// /home/gambot/dev/.agent-work/briefs/psd-animeeffects-parity.md). This test
// reads tests/fixtures/ae_corpus.txt, which tools/generate_fixtures.py builds
// from psd-tools' independent decode of each fixture: header, layer order,
// names, ids, rectangles, opacity/fill, blend mode, clipping, flags, mask
// rectangles/defaults/flags (including the real-mask fields), and the FNV-1a
// hash of every layer, mask, and composite channel in the bytes psd-core
// exposes. A mismatch is reported per field, not as a pass/fail guess.
//
// A group is one Layer built from the closing record (rect and serialized
// index) with the opening bounding record in groupSection, so both records'
// fields round-trip and the group rectangle is compared like any other.
#include "fixture_util.h"
#include "psd/psd.h"
#include "test_harness.h"

#include <cstdint>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct FileRecord {
    std::string name;
    std::uint16_t version = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint16_t depth = 0;
    std::uint16_t mode = 0;
    std::uint16_t channels = 0;
    std::uint16_t compression = 0;
    int layers = 0;
};

struct MaskRecord {
    bool present = false;
    psd::Rect rect;
    std::uint8_t defaultColor = 0;
    std::string flags; // 5 bits: positionRelativeToLayer, disabled, inverted,
                       // fromRender, parametersApplied
    bool real = false;
    psd::Rect realRect;
    int realDefault = -1;
    std::string realFlags;
};

struct LayerRecord {
    std::string file;
    int index = -1;
    int parent = -1;
    int depth = 0;
    std::string name;
    std::int32_t id = -1;
    psd::Rect rect;
    std::uint8_t opacity = 0;
    std::uint8_t fill = 0;
    std::string blend;
    std::uint8_t clipping = 0;
    std::uint8_t flags = 0;
    bool group = false;
    bool visible = false;
    MaskRecord mask;
};

struct ChannelRecord {
    int layer = -1; // -1 for the composite
    std::int16_t id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t hash = 0;
};

struct Corpus {
    std::vector<FileRecord> files;
    std::vector<LayerRecord> layers;
    std::map<std::pair<std::string, int>, std::vector<ChannelRecord>> layerChannels;
    std::map<std::string, std::vector<ChannelRecord>> compositeChannels;
};

[[nodiscard]] std::string unescape(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '%' && index + 2 < text.size()) {
            const auto hex = [](char value) -> int {
                if (value >= '0' && value <= '9') {
                    return value - '0';
                }
                if (value >= 'A' && value <= 'F') {
                    return value - 'A' + 10;
                }
                if (value >= 'a' && value <= 'f') {
                    return value - 'a' + 10;
                }
                return -1;
            };
            const int high = hex(text[index + 1]);
            const int low = hex(text[index + 2]);
            if (high >= 0 && low >= 0) {
                result.push_back(static_cast<char>((high << 4) | low));
                index += 2;
                continue;
            }
        }
        result.push_back(text[index]);
    }
    return result;
}

[[nodiscard]] std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> fields;
    std::size_t start = 0;
    for (;;) {
        const std::size_t tab = line.find('\t', start);
        if (tab == std::string::npos) {
            fields.push_back(line.substr(start));
            break;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return fields;
}

[[nodiscard]] int toInt(const std::string& text) {
    return std::stoi(text);
}

[[nodiscard]] std::uint64_t toHash(const std::string& text) {
    return std::stoull(text, nullptr, 16);
}

[[nodiscard]] bool loadCorpus(Corpus& corpus) {
    std::ifstream input(psdtest::fixturePath("ae_corpus.txt"));
    if (!input) {
        return false;
    }
    std::string line;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const std::vector<std::string> fields = splitTabs(line);
        if (fields.empty()) {
            continue;
        }
        if (fields[0] == "file" && fields.size() >= 10U) {
            FileRecord record;
            record.name = unescape(fields[1]);
            record.version = static_cast<std::uint16_t>(toInt(fields[2]));
            record.width = static_cast<std::uint32_t>(toInt(fields[3]));
            record.height = static_cast<std::uint32_t>(toInt(fields[4]));
            record.depth = static_cast<std::uint16_t>(toInt(fields[5]));
            record.mode = static_cast<std::uint16_t>(toInt(fields[6]));
            record.channels = static_cast<std::uint16_t>(toInt(fields[7]));
            record.compression = static_cast<std::uint16_t>(toInt(fields[8]));
            record.layers = toInt(fields[9]);
            corpus.files.push_back(record);
        } else if (fields[0] == "layer" && fields.size() >= 19U) {
            LayerRecord record;
            record.file = unescape(fields[1]);
            record.index = toInt(fields[2]);
            record.parent = toInt(fields[3]);
            record.depth = toInt(fields[4]);
            record.name = unescape(fields[5]);
            record.id = toInt(fields[6]);
            record.rect.top = toInt(fields[7]);
            record.rect.left = toInt(fields[8]);
            record.rect.bottom = toInt(fields[9]);
            record.rect.right = toInt(fields[10]);
            record.opacity = static_cast<std::uint8_t>(toInt(fields[11]));
            record.fill = static_cast<std::uint8_t>(toInt(fields[12]));
            record.blend = unescape(fields[13]);
            record.clipping = static_cast<std::uint8_t>(toInt(fields[14]));
            record.flags = static_cast<std::uint8_t>(toInt(fields[15]));
            record.group = toInt(fields[16]) != 0;
            record.visible = toInt(fields[17]) != 0;
            record.mask.present = toInt(fields[18]) != 0;
            if (record.mask.present) {
                if (fields.size() < 32U) {
                    return false;
                }
                record.mask.rect.top = toInt(fields[19]);
                record.mask.rect.left = toInt(fields[20]);
                record.mask.rect.bottom = toInt(fields[21]);
                record.mask.rect.right = toInt(fields[22]);
                record.mask.defaultColor =
                    static_cast<std::uint8_t>(toInt(fields[23]));
                record.mask.flags = fields[24];
                record.mask.real = toInt(fields[25]) != 0;
                if (record.mask.real) {
                    record.mask.realRect.top = toInt(fields[26]);
                    record.mask.realRect.left = toInt(fields[27]);
                    record.mask.realRect.bottom = toInt(fields[28]);
                    record.mask.realRect.right = toInt(fields[29]);
                    record.mask.realDefault = toInt(fields[30]);
                    record.mask.realFlags = fields[31];
                }
            }
            corpus.layers.push_back(record);
        } else if (fields[0] == "channel" && fields.size() >= 7U) {
            ChannelRecord record;
            record.layer = toInt(fields[2]);
            record.id = static_cast<std::int16_t>(toInt(fields[3]));
            record.width = static_cast<std::uint32_t>(toInt(fields[4]));
            record.height = static_cast<std::uint32_t>(toInt(fields[5]));
            record.hash = toHash(fields[6]);
            corpus.layerChannels[{unescape(fields[1]), record.layer}].push_back(
                record);
        } else if (fields[0] == "composite" && fields.size() >= 6U) {
            ChannelRecord record;
            record.layer = -1;
            record.id = static_cast<std::int16_t>(toInt(fields[2]));
            record.width = static_cast<std::uint32_t>(toInt(fields[3]));
            record.height = static_cast<std::uint32_t>(toInt(fields[4]));
            record.hash = toHash(fields[5]);
            corpus.compositeChannels[unescape(fields[1])].push_back(record);
        }
    }
    return !corpus.files.empty();
}

[[nodiscard]] std::uint64_t fnv1a64(const std::vector<std::byte>& bytes) {
    std::uint64_t hash = 0xCBF29CE484222325ULL;
    for (const auto value : bytes) {
        hash ^= std::to_integer<std::uint8_t>(value);
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

struct FlatLayer {
    const psd::Layer* layer = nullptr;
    int index = -1;
    int parent = -1;
    int depth = 0;
};

void flatten(const std::vector<psd::Layer>& layers, int parent, int depth,
             std::vector<FlatLayer>& out) {
    for (const auto& layer : layers) {
        FlatLayer flat;
        flat.layer = &layer;
        flat.index = static_cast<int>(out.size());
        flat.parent = parent;
        flat.depth = depth;
        out.push_back(flat);
        flatten(layer.children, flat.index, depth + 1, out);
    }
}

[[nodiscard]] std::string flagText(const bool (&bits)[5]) {
    std::string text;
    for (const bool bit : bits) {
        text.push_back(bit ? '1' : '0');
    }
    return text;
}

[[nodiscard]] bool flagsMatch(const bool (&actual)[5],
                              const std::string& expected) {
    return expected.size() == 5U && flagText(actual) == expected;
}

[[nodiscard]] const psd::Channel* findChannel(const std::vector<psd::Channel>& channels,
                                              std::int16_t id) {
    for (const auto& channel : channels) {
        if (channel.id == id) {
            return &channel;
        }
    }
    return nullptr;
}

} // namespace

PSD_TEST(ae_importable_corpus_matches_psd_tools) {
    Corpus corpus;
    // loadCorpus appends to the corpus, so evaluate it once: REQUIRE tests its
    // condition twice.
    const bool loaded = loadCorpus(corpus);
    REQUIRE(ctx, loaded);
    REQUIRE(ctx, corpus.files.size() >= 6U);

    for (const auto& file : corpus.files) {
        // This is the shape AnimeEffects' loader accepts; if a fixture stops
        // matching it, the corpus is no longer the migration guard.
        CHECK_EQ(ctx, file.version, 1);
        CHECK_EQ(ctx, file.mode, 3); // RGB
        CHECK_EQ(ctx, file.depth, 8);

        auto document = psdtest::requireDocument(ctx, file.name);
        REQUIRE(ctx, document.has_value());
        CHECK_EQ(ctx, document->header.version, file.version);
        CHECK_EQ(ctx, document->header.width, file.width);
        CHECK_EQ(ctx, document->header.height, file.height);
        CHECK_EQ(ctx, document->header.depth, file.depth);
        CHECK_EQ(ctx, document->header.colorMode, file.mode);
        CHECK_EQ(ctx, document->header.channels, file.channels);
        REQUIRE(ctx, document->composite != nullptr);
        CHECK_EQ(ctx, document->composite->compression, file.compression);
        // A valid AE-importable file must not gain a diagnostic.
        if (!document->diagnostics.empty()) {
            ctx.fail(file.name + ": " +
                         std::to_string(document->diagnostics.size()) +
                         " diagnostic(s) on a valid file; first: " +
                         document->diagnostics.items().front().message,
                     __FILE__, __LINE__);
        }
        CHECK_EQ(ctx, document->diagnostics.size(), 0U);

        std::vector<FlatLayer> flat;
        flatten(document->layers, -1, 0, flat);
        std::size_t expectedLayers = 0;
        for (const auto& layer : corpus.layers) {
            if (layer.file == file.name) {
                ++expectedLayers;
            }
        }
        CHECK_EQ(ctx, flat.size(), expectedLayers);
        if (!flat.empty()) {
            CHECK_EQ(ctx, flat.size(),
                     static_cast<std::size_t>(file.layers));
        }

        for (const auto& expected : corpus.layers) {
            if (expected.file != file.name) {
                continue;
            }
            REQUIRE(ctx, static_cast<std::size_t>(expected.index) <
                             flat.size());
            const FlatLayer& actual = flat[static_cast<std::size_t>(
                expected.index)];
            const std::string scope =
                file.name + " layer[" + std::to_string(expected.index) + "] \"" +
                expected.name + "\"";
            CHECK_EQ(ctx, actual.index, expected.index);
            CHECK_EQ(ctx, actual.parent, expected.parent);
            CHECK_EQ(ctx, actual.depth, expected.depth);
            if (actual.layer->displayName() != expected.name) {
                ctx.fail(scope + ": name [" + actual.layer->displayName() +
                             "] expected [" + expected.name + "]",
                         __FILE__, __LINE__);
            }
            CHECK_EQ(ctx, actual.layer->psdId, expected.id);
            CHECK(ctx, actual.layer->rect == expected.rect);
            if (expected.group) {
                CHECK(ctx, actual.layer->groupSection.has_value());
            }
            CHECK_EQ(ctx, actual.layer->opacity, expected.opacity);
            CHECK_EQ(ctx, actual.layer->fillOpacity, expected.fill);
            CHECK_EQ(ctx, psd::fourccToString(actual.layer->blendMode),
                     expected.blend);
            CHECK_EQ(ctx, actual.layer->clipping, expected.clipping);
            CHECK_EQ(ctx, actual.layer->flags, expected.flags);
            CHECK_EQ(ctx, actual.layer->isGroup(), expected.group);
            CHECK_EQ(ctx, actual.layer->visible(), expected.visible);
            CHECK_EQ(ctx, actual.layer->mask.has_value(),
                     expected.mask.present);
            if (expected.mask.present) {
                REQUIRE(ctx, actual.layer->mask.has_value());
                const psd::Mask& mask = *actual.layer->mask;
                CHECK(ctx, mask.rect == expected.mask.rect);
                CHECK_EQ(ctx, mask.defaultColor, expected.mask.defaultColor);
                const bool maskBits[5] = {
                    mask.positionRelativeToLayer(), mask.disabled(),
                    mask.inverted(), mask.fromRender(),
                    mask.parametersApplied()};
                if (!flagsMatch(maskBits, expected.mask.flags)) {
                    ctx.fail(scope + ": mask flags [" + flagText(maskBits) +
                                 "] expected [" + expected.mask.flags + "]",
                             __FILE__, __LINE__);
                }
                CHECK(ctx, flagsMatch(maskBits, expected.mask.flags));
                CHECK_EQ(ctx, mask.hasReal, expected.mask.real);
                if (expected.mask.real) {
                    CHECK(ctx, mask.realRect == expected.mask.realRect);
                    CHECK_EQ(ctx, static_cast<int>(mask.realUserBackground),
                             expected.mask.realDefault);
                    const bool realBits[5] = {
                        mask.realPositionRelativeToLayer(),
                        mask.realDisabled(), mask.realInverted(),
                        mask.realFromRender(), mask.realParametersApplied()};
                    if (!flagsMatch(realBits, expected.mask.realFlags)) {
                        ctx.fail(scope + ": real mask flags [" +
                                     flagText(realBits) + "] expected [" +
                                     expected.mask.realFlags + "]",
                                 __FILE__, __LINE__);
                    }
                    CHECK(ctx, flagsMatch(realBits, expected.mask.realFlags));
                }
            }

            const auto channels =
                corpus.layerChannels.find({file.name, expected.index});
            if (channels == corpus.layerChannels.end()) {
                continue;
            }
            std::size_t checked = 0;
            for (const auto& recorded : channels->second) {
                const psd::Channel* channel =
                    findChannel(actual.layer->channels, recorded.id);
                if (channel == nullptr) {
                    ctx.fail(scope + ": channel " +
                                 std::to_string(recorded.id) + " missing",
                             __FILE__, __LINE__);
                    continue;
                }
                if (!channel->decoded()) {
                    ctx.fail(scope + ": channel " +
                                 std::to_string(recorded.id) +
                                 " is not decoded",
                             __FILE__, __LINE__);
                    continue;
                }
                CHECK_EQ(ctx, channel->data->width, recorded.width);
                CHECK_EQ(ctx, channel->data->height, recorded.height);
                CHECK_EQ(ctx, fnv1a64(channel->data->bytes), recorded.hash);
                ++checked;
            }
            CHECK_EQ(ctx, checked, channels->second.size());
        }

        const auto composite = corpus.compositeChannels.find(file.name);
        REQUIRE(ctx, composite != corpus.compositeChannels.end());
        CHECK_EQ(ctx, document->composite->channels.size(),
                 composite->second.size());
        for (const auto& recorded : composite->second) {
            REQUIRE(ctx, static_cast<std::size_t>(recorded.id) <
                             document->composite->channels.size());
            const psd::Channel& channel =
                document->composite->channels[static_cast<std::size_t>(
                    recorded.id)];
            CHECK_EQ(ctx, channel.id, recorded.id);
            if (!channel.decoded()) {
                ctx.fail(file.name + ": composite channel " +
                             std::to_string(recorded.id) + " is not decoded",
                         __FILE__, __LINE__);
                continue;
            }
            CHECK_EQ(ctx, channel.data->width, recorded.width);
            CHECK_EQ(ctx, channel.data->height, recorded.height);
            CHECK_EQ(ctx, fnv1a64(channel.data->bytes), recorded.hash);
        }
    }
}

PSD_TEST(ae_importable_corpus_lazy_decode_matches_psd_tools) {
    // The same ground truth, decoded one channel at a time through Reader.
    // These files are raw/RLE, so a lazy read must produce exactly the bytes
    // psd-tools recorded and must not add a diagnostic.
    Corpus corpus;
    const bool loaded = loadCorpus(corpus);
    REQUIRE(ctx, loaded);
    REQUIRE(ctx, corpus.files.size() >= 6U);

    psd::ReadOptions options;
    options.lazyChannels = true;
    std::size_t decodedChannels = 0;
    for (const auto& file : corpus.files) {
        auto reader =
            psd::Reader::open(psdtest::fixturePath(file.name), options);
        if (!reader.ok()) {
            ctx.fail(file.name + ": Reader::open failed: " +
                         psd::errorCodeName(reader.status().code) + ": " +
                         reader.status().message,
                     __FILE__, __LINE__);
            continue;
        }
        const psd::Reader& source = reader.value();
        const psd::Document& document = source.document();
        if (!document.diagnostics.empty()) {
            ctx.fail(file.name + ": " +
                         std::to_string(document.diagnostics.size()) +
                         " diagnostic(s) on a valid lazy file; first: " +
                         document.diagnostics.items().front().message,
                     __FILE__, __LINE__);
        }
        CHECK_EQ(ctx, document.diagnostics.size(), 0U);
        CHECK_EQ(ctx, document.header.version, file.version);
        CHECK_EQ(ctx, document.header.width, file.width);
        CHECK_EQ(ctx, document.header.height, file.height);

        std::vector<FlatLayer> flat;
        flatten(document.layers, -1, 0, flat);
        for (const auto& expected : corpus.layers) {
            if (expected.file != file.name) {
                continue;
            }
            const std::string scope =
                file.name + " layer[" + std::to_string(expected.index) + "]";
            REQUIRE(ctx, static_cast<std::size_t>(expected.index) <
                             flat.size());
            const FlatLayer& actual = flat[static_cast<std::size_t>(
                expected.index)];
            CHECK_EQ(ctx, actual.index, expected.index);
            CHECK_EQ(ctx, actual.parent, expected.parent);
            CHECK_EQ(ctx, actual.depth, expected.depth);

            const auto channels =
                corpus.layerChannels.find({file.name, expected.index});
            if (channels == corpus.layerChannels.end()) {
                continue;
            }
            for (const auto& recorded : channels->second) {
                const psd::Channel* channel =
                    findChannel(actual.layer->channels, recorded.id);
                if (channel == nullptr) {
                    ctx.fail(scope + ": channel " +
                                 std::to_string(recorded.id) + " missing",
                             __FILE__, __LINE__);
                    continue;
                }
                if (channel->decoded()) {
                    ctx.fail(scope + ": channel " +
                                 std::to_string(recorded.id) +
                                 " was decoded eagerly by a lazy read",
                             __FILE__, __LINE__);
                    continue;
                }
                auto decoded = source.decodeChannel(*channel);
                if (!decoded.ok()) {
                    ctx.fail(scope + ": channel " +
                                 std::to_string(recorded.id) +
                                 " lazy decode failed: " +
                                 std::string(psd::errorCodeName(
                                     decoded.status().code)) +
                                 ": " + decoded.status().message,
                             __FILE__, __LINE__);
                    continue;
                }
                CHECK_EQ(ctx, decoded.value()->width, recorded.width);
                CHECK_EQ(ctx, decoded.value()->height, recorded.height);
                CHECK_EQ(ctx, fnv1a64(decoded.value()->bytes), recorded.hash);
                ++decodedChannels;
            }
        }

        const auto composite = corpus.compositeChannels.find(file.name);
        REQUIRE(ctx, composite != corpus.compositeChannels.end());
        for (const auto& recorded : composite->second) {
            auto decoded = source.decodeCompositeChannel(recorded.id);
            if (!decoded.ok()) {
                ctx.fail(file.name + ": composite channel " +
                             std::to_string(recorded.id) +
                             " lazy decode failed: " +
                             std::string(
                                 psd::errorCodeName(decoded.status().code)) +
                             ": " + decoded.status().message,
                         __FILE__, __LINE__);
                continue;
            }
            CHECK_EQ(ctx, decoded.value()->width, recorded.width);
            CHECK_EQ(ctx, decoded.value()->height, recorded.height);
            CHECK_EQ(ctx, fnv1a64(decoded.value()->bytes), recorded.hash);
            ++decodedChannels;
        }
    }
    CHECK(ctx, decodedChannels >= 35U);
}
