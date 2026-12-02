#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace astral::core {

enum class ErrorCode : uint32_t {
    None = 0,
    InvalidArgument,
    NotFound,
    AlreadyExists,
    OutOfMemory,
    OutOfRange,
    IoError,
    ParseError,
    Unsupported,
    DeviceError,
    ValidationFailed,
    Timeout,
    Cancelled,
    InternalError,
};

struct Error {
    ErrorCode code = ErrorCode::InternalError;
    std::string message;

    [[nodiscard]] static Error make(ErrorCode c, std::string msg) {
        return Error{c, std::move(msg)};
    }
};

template <typename T, typename E = Error>
class Result {
public:
    Result(T value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : storage_(std::move(value)) {}
    Result(E error) noexcept(std::is_nothrow_move_constructible_v<E>)
        : storage_(std::move(error)) {}

    [[nodiscard]] bool ok() const noexcept { return std::holds_alternative<T>(storage_); }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] T& value() & { return std::get<T>(storage_); }
    [[nodiscard]] const T& value() const& { return std::get<T>(storage_); }
    [[nodiscard]] T&& value() && { return std::get<T>(std::move(storage_)); }

    [[nodiscard]] E& error() & { return std::get<E>(storage_); }
    [[nodiscard]] const E& error() const& { return std::get<E>(storage_); }

    [[nodiscard]] T value_or(T fallback) const {
        return ok() ? std::get<T>(storage_) : std::move(fallback);
    }

private:
    std::variant<T, E> storage_;
};

template <typename E>
class Result<void, E> {
public:
    Result() noexcept : ok_(true) {}
    Result(E error) noexcept(std::is_nothrow_move_constructible_v<E>)
        : ok_(false), error_(std::move(error)) {}

    [[nodiscard]] static Result success() noexcept { return Result{}; }
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] explicit operator bool() const noexcept { return ok_; }

    [[nodiscard]] E& error() & { return error_; }
    [[nodiscard]] const E& error() const& { return error_; }

private:
    bool ok_ = false;
    E error_{};
};

} // namespace astral::core
