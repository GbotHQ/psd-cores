// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/model.h"
#include "psd/result.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace psd {

/// Default memory budget used when ReadOptions::memoryBudget is zero. It is a
/// library default, not an application cap; callers may raise or lower it.
inline constexpr std::uint64_t kDefaultMemoryBudget =
    1024ULL * 1024ULL * 1024ULL;

struct ReadOptions {
    /// Upper bound for decoded channel bytes held by the returned Document.
    /// 0 selects kDefaultMemoryBudget. Exceeding the budget fails the read
    /// with ErrorCode::MemoryBudgetExceeded; the reader never returns a
    /// partially decoded document silently.
    std::uint64_t memoryBudget = 0;
    /// Decode layer channel data (raw, RLE, ZIP, and ZIP with prediction).
    bool decodeChannels = true;
    /// Decode the merged composite (raw, RLE, ZIP, and ZIP with prediction).
    bool decodeComposite = true;
    /// Record channel payload spans instead of decoding pixels during read().
    ///
    /// With this set, every Channel carries `dataOffset`, `width`, and
    /// `height`, but no `data`; the merged composite (when `decodeComposite`
    /// is true) is still parsed as structure. Decode a channel later with
    /// psd::decodeChannel() or a psd::Reader. Nothing is charged against
    /// `memoryBudget` at read time because no pixels are resident; each later
    /// decode call applies its own budget.
    ///
    /// This only defers pixel decoding; it does not change what structure is
    /// parsed. `decodeChannels = false` and `decodeComposite = false` keep
    /// their meaning: no pixels are decoded at read time, and
    /// `decodeComposite = false` still leaves Document::composite null.
    /// Channel spans are recorded by every read, so a channel from a
    /// structure-only read can also be decoded with decodeChannel(). The
    /// default (false) leaves read() and its memory accounting exactly as
    /// before. Payload corruption and truncation are reported by the decode
    /// call, not by the structure read.
    bool lazyChannels = false;
};

/// Parse a PSD or PSB document from memory. The input must stay alive only for
/// the duration of the call; decoded data is copied into the Document.
///
/// Group nesting deeper than kMaxLayerDepth is flattened at the enclosing
/// level and reported through DiagnosticCode::LayerStructureRepaired; the
/// reader never recurses without that bound.
[[nodiscard]] Result<Document> read(std::span<const std::byte> bytes,
                                    const ReadOptions& options = {});

/// Parse a PSD or PSB document from a file. The whole file is read into
/// memory first.
[[nodiscard]] Result<Document> read(const std::filesystem::path& path,
                                    const ReadOptions& options = {});

/// Decode one layer, mask, or group-section channel from the file image it was
/// parsed from.
///
/// `bytes` must be the same bytes that produced `channel`, and `channel` must
/// come from that document's layer tree. Merged-image channels are not
/// supported here because their RLE row-count table and ZIP stream are shared
/// by all planes; use Reader::decodeCompositeChannel().
///
/// The result is a new shared_ptr<const ChannelData> owned by the caller. The
/// reader never stores or caches it, and `channel` is not modified, so
/// dropping the pointer frees the decoded plane. When `channel.data` is
/// already set (an eager read, or a decode that was stored by the caller) that
/// pointer is returned unchanged.
///
/// `memoryBudget` bounds this call: the channel's decoded size (plus codec
/// scratch) is charged before allocation, and an over-budget or corrupt
/// channel fails with no partial ChannelData. 0 selects kDefaultMemoryBudget.
/// The bytes passed here are not charged: they are the caller's buffer.
[[nodiscard]] Result<std::shared_ptr<const ChannelData>>
decodeChannel(std::span<const std::byte> bytes, const Channel& channel,
              std::uint64_t memoryBudget = 0);

/// A parsed document plus the bytes it came from, for on-demand channel
/// decode.
///
/// open() parses exactly like read() with ReadOptions::lazyChannels forced on:
/// layer, mask, group-section, and merged-image channels keep their payload
/// spans but carry no decoded pixels. Each decode call returns a fresh
/// shared_ptr<const ChannelData>; the Reader never caches pixels, so residency
/// is whatever the caller still holds. Decoding the same channel twice
/// therefore decodes it twice.
///
/// Ownership and lifetime:
///
/// - The Reader owns a snapshot of the source bytes. open(span) copies the
///   span; open(path) reads the file once. Later changes to the file on disk
///   are not observed, and the caller's buffer may be freed after open().
/// - Destroying the Reader frees the byte snapshot and the Document. A
///   ChannelData returned by a decode call owns its own bytes and stays valid
///   after the Reader is destroyed; a Channel or Layer reference passed back
///   to the Reader must not outlive it.
/// - Each call applies its own budget (the ReadOptions::memoryBudget passed to
///   open() by default, or the per-call override). The byte snapshot and the
///   document structure are not charged, and decoded planes returned by
///   earlier calls are not counted against later calls. The caller decides how
///   many to keep resident.
/// - A ZIP merged image is one deflate stream for all planes, so decoding one
///   of its planes inflates the whole composite transiently under the call's
///   budget before returning the requested plane. Raw and RLE merged images
///   decode one plane at a time. A layer channel is always one plane's stream.
/// - Calls are const and do not mutate the document, but they are not
///   synchronized; concurrent decodes on one Reader need external locking.
class Reader {
public:
    /// Parse from memory. `options` is copied; lazyChannels is forced on.
    [[nodiscard]] static Result<Reader>
    open(std::span<const std::byte> bytes, const ReadOptions& options = {});

    /// Read and parse from a file. The file is read once; later on-disk
    /// changes are not observed.
    [[nodiscard]] static Result<Reader>
    open(const std::filesystem::path& path,
         const ReadOptions& options = {});

    Reader(Reader&&) noexcept;
    Reader& operator=(Reader&&) noexcept;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    ~Reader();

    [[nodiscard]] const Document& document() const noexcept;
    [[nodiscard]] const Header& header() const noexcept;
    /// Budget used by a decode call that does not override it.
    [[nodiscard]] std::uint64_t memoryBudget() const noexcept;

    /// Decode one channel of document(). `channel` must come from this
    /// Reader's document. `memoryBudget` is per call; 0 uses memoryBudget().
    [[nodiscard]] Result<std::shared_ptr<const ChannelData>>
    decodeChannel(const Channel& channel,
                  std::uint64_t memoryBudget = 0) const;

    /// Decode `layer.channels` in record order (pixel, alpha, and mask
    /// channels). One budget covers the whole layer; on failure no partial
    /// vector is returned. A group's opening-record channels live in
    /// `layer.groupSection->channels` and are decoded with decodeChannel().
    [[nodiscard]] Result<std::vector<std::shared_ptr<const ChannelData>>>
    decodeLayer(const Layer& layer, std::uint64_t memoryBudget = 0) const;

    /// Decode one merged-image channel by id (0..n-1, -1 for transparency).
    /// Fails when the document has no merged-image structure (for example a
    /// read with decodeComposite = false).
    [[nodiscard]] Result<std::shared_ptr<const ChannelData>>
    decodeCompositeChannel(std::int16_t id,
                           std::uint64_t memoryBudget = 0) const;

private:
    Reader();
    [[nodiscard]] static Result<Reader>
    finishOpen(Reader& reader, const ReadOptions& options);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace psd
