// SPDX-License-Identifier: BSD-2-Clause
#include "psd/writer.h"

#include <filesystem>
#include <ostream>

namespace psd {
namespace {

[[nodiscard]] Status notImplemented() {
    return Status::failure(
        ErrorCode::NotImplemented,
        "PSD/PSB writing is not implemented in psd-core 0.1 (planned for P2)");
}

} // namespace

Result<void> write(const Document& /*document*/,
                   const WriteOptions& /*options*/, std::ostream& /*output*/) {
    return Result<void>(notImplemented());
}

Result<void> write(const Document& /*document*/,
                   const WriteOptions& /*options*/,
                   const std::filesystem::path& /*path*/) {
    // Intentionally does not create or truncate the destination.
    return Result<void>(notImplemented());
}

} // namespace psd
