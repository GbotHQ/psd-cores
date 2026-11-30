// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include "psd/model.h"
#include "psd/result.h"

#include <cstdint>
#include <filesystem>
#include <ostream>

namespace psd {

struct WriteOptions {
    std::uint16_t depth = 8;
    std::uint16_t version = 1; ///< 2 for PSB
    bool preserveUnknown = true;
    bool writeComposite = true;
};

/// Serialize a document as PSD or PSB.
///
/// Writing is not implemented in this release. Both overloads return
/// ErrorCode::NotImplemented and do not touch their destination.
[[nodiscard]] Result<void> write(const Document& document,
                                 const WriteOptions& options,
                                 std::ostream& output);

[[nodiscard]] Result<void> write(const Document& document,
                                 const WriteOptions& options,
                                 const std::filesystem::path& path);

} // namespace psd
