// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#define PSD_CORE_VERSION_MAJOR 0
#define PSD_CORE_VERSION_MINOR 2
#define PSD_CORE_VERSION_PATCH 0
#define PSD_CORE_VERSION_STRING "0.2.0"

namespace psd {

[[nodiscard]] const char* versionString() noexcept;

} // namespace psd
