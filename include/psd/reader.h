// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/model.h"
#include "psd/result.h"

#include <cstdint>
#include <filesystem>
#include <span>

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

} // namespace psd
