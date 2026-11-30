// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace psd {

enum class Severity : std::uint8_t {
    Info,
    Warning,
    Error,
};

/// Machine-readable diagnostic categories. New codes are additive.
enum class DiagnosticCode : std::uint16_t {
    None = 0,
    UnsupportedCompression,
    UnsupportedBitDepth,
    UnsupportedColorMode,
    UnsupportedFeature,
    UnsupportedMaskParameters,
    MalformedBlock,
    TruncatedBlock,
    InvalidValue,
    LayerStructureRepaired,
    UnknownSectionDivider,
    MissingComposite,
    MemoryBudget,
    TrailingBytes,
    DuplicateLayerInfo,
    /// A block was not written because preserveUnknown is false.
    PreservationDropped,
    /// A name character had no MacRoman representation and was replaced.
    UnrepresentableText,
};

[[nodiscard]] const char* severityName(Severity severity) noexcept;
[[nodiscard]] const char* diagnosticCodeName(DiagnosticCode code) noexcept;

/// One parser observation. `offset` is the byte offset in the source file;
/// `layerPath` identifies the layer record when the observation is layer
/// scoped. Diagnostics do not replace a result: they describe data that was
/// skipped, clamped, preserved as raw bytes, or interpreted with reduced
/// fidelity.
struct Diagnostic {
    Severity severity = Severity::Info;
    DiagnosticCode code = DiagnosticCode::None;
    std::string message;
    std::uint64_t offset = 0;
    std::string layerPath;
};

class Diagnostics {
public:
    /// Hostile files can produce one observation per block. Diagnostics are
    /// observations rather than document data, so they are bounded: at most
    /// this many items are retained, messages are capped at
    /// kMaxMessageBytes, and layer paths at kMaxLayerPathBytes. Further
    /// observations are counted in suppressed().
    static constexpr std::size_t kMaxItems = 4096U;
    static constexpr std::size_t kMaxMessageBytes = 1024U;
    static constexpr std::size_t kMaxLayerPathBytes = 512U;

    void add(Severity severity, DiagnosticCode code, std::string message,
             std::uint64_t offset = 0, std::string_view layerPath = {});

    [[nodiscard]] const std::vector<Diagnostic>& items() const noexcept {
        return items_;
    }
    [[nodiscard]] bool empty() const noexcept { return items_.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return items_.size(); }
    [[nodiscard]] bool hasErrors() const noexcept;
    /// Observations dropped after the item limit was reached.
    [[nodiscard]] std::size_t suppressed() const noexcept {
        return suppressed_;
    }

    [[nodiscard]] std::size_t count(Severity severity) const noexcept;
    [[nodiscard]] std::size_t count(DiagnosticCode code) const noexcept;

private:
    std::vector<Diagnostic> items_;
    std::size_t suppressed_ = 0;
};

} // namespace psd
