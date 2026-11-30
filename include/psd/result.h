// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace psd {

/// Error codes returned by the public API. Parsing failures never throw; they
/// are reported through Status and Result.
enum class ErrorCode : std::uint16_t {
    None = 0,
    IoError,
    InvalidSignature,
    UnsupportedVersion,
    Truncated,
    Malformed,
    InvalidHeader,
    UnsupportedFeature,
    MemoryBudgetExceeded,
    NotImplemented,
};

[[nodiscard]] const char* errorCodeName(ErrorCode code) noexcept;

/// A failure value: code, human-readable message, and the byte offset in the
/// source where the problem was detected (0 when not applicable).
struct Status {
    ErrorCode code = ErrorCode::None;
    std::string message;
    std::uint64_t offset = 0;

    [[nodiscard]] bool ok() const noexcept { return code == ErrorCode::None; }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] static Status success() noexcept { return {}; }
    [[nodiscard]] static Status failure(ErrorCode code, std::string message,
                                        std::uint64_t offset = 0);
};

/// Result<T> carries either a value or a Status. T must be movable. All public
/// entry points return Result<T>; format errors are never exceptions.
template <typename T>
class Result {
    static_assert(std::is_move_constructible_v<T>,
                  "Result<T> requires a movable T");

public:
    Result(T value) : value_(std::move(value)), status_(Status::success()) {}
    Result(Status status) : status_(std::move(status)) {}

    [[nodiscard]] bool ok() const noexcept { return value_.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] T& value() & {
        if (!value_) {
            throw std::logic_error(
                "psd::Result::value() called on a failed result: " +
                status_.message);
        }
        return *value_;
    }
    [[nodiscard]] const T& value() const& {
        if (!value_) {
            throw std::logic_error(
                "psd::Result::value() called on a failed result: " +
                status_.message);
        }
        return *value_;
    }
    [[nodiscard]] T&& value() && {
        if (!value_) {
            throw std::logic_error(
                "psd::Result::value() called on a failed result: " +
                status_.message);
        }
        return std::move(*value_);
    }

    [[nodiscard]] const Status& status() const noexcept { return status_; }
    [[nodiscard]] Status& status() noexcept { return status_; }

private:
    std::optional<T> value_;
    Status status_;
};

/// Result<void> specialization for operations that only report success.
template <>
class Result<void> {
public:
    Result() = default;
    Result(Status status) : status_(std::move(status)) {}

    [[nodiscard]] bool ok() const noexcept { return status_.ok(); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] const Status& status() const noexcept { return status_; }
    [[nodiscard]] Status& status() noexcept { return status_; }

private:
    Status status_ = Status::success();
};

} // namespace psd
