// SPDX-License-Identifier: BSD-2-Clause
//
// Model digest shared by the fuzz targets and tools/psd-validate. It hashes
// the parts of a Document the reader and writer promise to preserve, so a
// write/read round-trip can be checked without a second full comparison
// implementation. Fields the format may legitimately normalize (Pascal/UTF-16
// names, regenerated section tags, group section placeholders) are excluded.
#pragma once

#include "psd/psd.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace psdfuzz {

inline constexpr std::uint64_t kFnvOffset = 1469598103934665603ULL;
inline constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

inline void mix(std::uint64_t& hash, std::uint64_t value) noexcept {
    hash ^= value;
    hash *= kFnvPrime;
}

inline void mixBytes(std::uint64_t& hash,
                     std::span<const std::byte> bytes) noexcept {
    mix(hash, static_cast<std::uint64_t>(bytes.size()));
    for (const std::byte value : bytes) {
        hash ^= std::to_integer<std::uint8_t>(value);
        hash *= kFnvPrime;
    }
}

inline void mixFourcc(std::uint64_t& hash,
                      const std::array<char, 4>& code) noexcept {
    for (const char value : code) {
        hash ^= static_cast<std::uint8_t>(
            static_cast<unsigned char>(value));
        hash *= kFnvPrime;
    }
}

[[nodiscard]] inline bool keyIs(std::string_view key,
                                const std::array<char, 4>& code) noexcept {
    if (key.size() != 4U) {
        return false;
    }
    for (std::size_t index = 0; index < 4U; ++index) {
        if (key[index] != code[index]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool isInterpretedLayerKey(
    const std::array<char, 4>& key) noexcept {
    return keyIs("lyid", key) || keyIs("luni", key) || keyIs("lsct", key) ||
           keyIs("lsdk", key) || keyIs("iOpa", key);
}

[[nodiscard]] inline bool isRegeneratedGlobalKey(
    const std::array<char, 4>& key) noexcept {
    return keyIs("Lr16", key) || keyIs("Lr32", key);
}

struct DigestOptions {
    /// Compare unknown additional-info blocks and unknown image resources.
    /// The writer drops them when preserveUnknown is false.
    bool preserveUnknown = true;
};

struct Digest {
    std::uint64_t header = kFnvOffset;
    std::uint64_t body = kFnvOffset;
    std::uint64_t layers = kFnvOffset;
    std::uint64_t composite = kFnvOffset;
    std::uint64_t resources = kFnvOffset;
    std::uint64_t globalTags = kFnvOffset;
    std::size_t layerCount = 0;
    std::size_t maxDepth = 0;
    std::size_t decodedChannels = 0;
    std::size_t decodedBytes = 0;
    std::size_t compositeChannels = 0;
    bool hasComposite = false;
};

inline void digestMask(std::uint64_t& hash, const psd::Mask& mask) {
    mix(hash, static_cast<std::uint32_t>(mask.rect.top));
    mix(hash, static_cast<std::uint32_t>(mask.rect.left));
    mix(hash, static_cast<std::uint32_t>(mask.rect.bottom));
    mix(hash, static_cast<std::uint32_t>(mask.rect.right));
    mix(hash, mask.defaultColor);
    mix(hash, mask.flags);
    mix(hash, mask.hasReal ? 1U : 0U);
    mix(hash, mask.realFlags);
    mix(hash, mask.realUserBackground);
    mix(hash, static_cast<std::uint32_t>(mask.realRect.top));
    mix(hash, static_cast<std::uint32_t>(mask.realRect.left));
    mix(hash, static_cast<std::uint32_t>(mask.realRect.bottom));
    mix(hash, static_cast<std::uint32_t>(mask.realRect.right));
    mixBytes(hash, mask.extra);
}

inline void digestChannel(std::uint64_t& hash, const psd::Channel& channel,
                          Digest& digest, bool countStats) {
    mix(hash, static_cast<std::uint16_t>(channel.id));
    mix(hash, channel.compression);
    mix(hash, channel.depth);
    mix(hash, channel.decoded() ? 1U : 0U);
    if (channel.data != nullptr) {
        if (countStats) {
            ++digest.decodedChannels;
            digest.decodedBytes += channel.data->bytes.size();
        }
        mix(hash, channel.data->width);
        mix(hash, channel.data->height);
        mix(hash, channel.data->depth);
        mixBytes(hash, channel.data->bytes);
    }
}

inline void digestLayer(std::uint64_t& hash, const psd::Layer& layer,
                        std::uint32_t depth, const DigestOptions& options,
                        Digest& digest) {
    ++digest.layerCount;
    if (depth > digest.maxDepth) {
        digest.maxDepth = depth;
    }
    mix(hash, 0x4c415945ULL); // "LAYE"
    mix(hash, depth);
    mix(hash, static_cast<std::uint32_t>(layer.psdId));
    mix(hash, static_cast<std::uint32_t>(layer.rect.top));
    mix(hash, static_cast<std::uint32_t>(layer.rect.left));
    mix(hash, static_cast<std::uint32_t>(layer.rect.bottom));
    mix(hash, static_cast<std::uint32_t>(layer.rect.right));
    mix(hash, static_cast<std::uint8_t>(layer.kind));
    mix(hash, layer.opacity);
    mix(hash, layer.fillOpacity);
    mix(hash, layer.clipping);
    mix(hash, layer.flags);
    mixFourcc(hash, layer.blendMode);
    mix(hash, layer.mask.has_value() ? 1U : 0U);
    if (layer.mask.has_value()) {
        digestMask(hash, *layer.mask);
    }
    mixBytes(hash, layer.blendingRanges);

    mix(hash, static_cast<std::uint64_t>(layer.channels.size()));
    for (const auto& channel : layer.channels) {
        digestChannel(hash, channel, digest, true);
    }

    if (options.preserveUnknown) {
        std::size_t unknown = 0;
        for (const auto& tag : layer.additionalInfo) {
            if (!isInterpretedLayerKey(tag.key)) {
                ++unknown;
            }
        }
        mix(hash, static_cast<std::uint64_t>(unknown));
        for (const auto& tag : layer.additionalInfo) {
            if (isInterpretedLayerKey(tag.key)) {
                continue;
            }
            mixFourcc(hash, tag.signature);
            mixFourcc(hash, tag.key);
            mixBytes(hash, tag.data);
        }
    }

    mix(hash, static_cast<std::uint64_t>(layer.children.size()));
    for (const auto& child : layer.children) {
        digestLayer(hash, child, depth + 1U, options, digest);
    }
    mix(hash, 0x454e4421ULL); // "END!"
}

[[nodiscard]] inline Digest digestDocument(const psd::Document& document,
                                           DigestOptions options = {}) {
    Digest digest;
    mix(digest.header, document.header.channels);
    mix(digest.header, document.header.height);
    mix(digest.header, document.header.width);
    mix(digest.header, document.header.depth);
    mix(digest.header, document.header.colorMode);
    mix(digest.header, document.mergedTransparency ? 1U : 0U);

    mixBytes(digest.body, document.colorModeData);
    mixBytes(digest.body, document.globalLayerMaskInfo);
    mix(digest.body, document.resolution.has_value() ? 1U : 0U);
    if (document.resolution.has_value()) {
        const psd::Resolution& resolution = *document.resolution;
        mix(digest.body, std::bit_cast<std::uint64_t>(resolution.horizontal));
        mix(digest.body, std::bit_cast<std::uint64_t>(resolution.vertical));
        mix(digest.body, resolution.horizontalUnit);
        mix(digest.body, resolution.verticalUnit);
        mix(digest.body, resolution.widthUnit);
        mix(digest.body, resolution.heightUnit);
    }

    for (const auto& layer : document.layers) {
        digestLayer(digest.layers, layer, 1U, options, digest);
    }
    mix(digest.layers, static_cast<std::uint64_t>(document.layers.size()));

    if (document.composite != nullptr) {
        digest.hasComposite = true;
        mix(digest.composite, document.composite->compression);
        mix(digest.composite,
            static_cast<std::uint64_t>(document.composite->channels.size()));
        for (const auto& channel : document.composite->channels) {
            ++digest.compositeChannels;
            digestChannel(digest.composite, channel, digest, false);
        }
    } else {
        mix(digest.composite, 0U);
    }

    for (const auto& resource : document.imageResources) {
        if (!options.preserveUnknown && resource.id != 1005U &&
            resource.id != 1039U) {
            continue;
        }
        mix(digest.resources, resource.id);
        mixFourcc(digest.resources, resource.signature);
        // Resource 1005 is regenerated from Document::resolution when that
        // value is present, and Resolution does not retain unknown trailing
        // bytes in the block. Without a parsed resolution the original bytes
        // must be preserved and can be compared.
        if (resource.id != 1005U || !document.resolution.has_value()) {
            mixBytes(digest.resources, resource.data);
        }
    }

    if (options.preserveUnknown) {
        for (const auto& tag : document.globalAdditionalInfo) {
            if (isRegeneratedGlobalKey(tag.key)) {
                continue;
            }
            mixFourcc(digest.globalTags, tag.signature);
            mixFourcc(digest.globalTags, tag.key);
            mixBytes(digest.globalTags, tag.data);
        }
    }
    return digest;
}

[[nodiscard]] inline bool sameStructure(const Digest& left,
                                        const Digest& right) noexcept {
    return left.header == right.header && left.body == right.body &&
           left.layers == right.layers && left.composite == right.composite &&
           left.resources == right.resources &&
           left.globalTags == right.globalTags &&
           left.layerCount == right.layerCount &&
           left.maxDepth == right.maxDepth &&
           left.decodedChannels == right.decodedChannels &&
           left.decodedBytes == right.decodedBytes &&
           left.compositeChannels == right.compositeChannels &&
           left.hasComposite == right.hasComposite;
}

} // namespace psdfuzz
