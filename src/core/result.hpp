#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace aurry {

enum class ErrorCode : uint32_t {
    Ok = 0,
    InvalidArgument,
    NotFound,
    AlreadyExists,
    IoError,
    ParseError,
    SqlError,
    Cancelled,
    EncodingError,
    FormatError,
    WorkspaceError,
    InternalError,
};

struct SqlErrorLocation {
    int32_t line = 0;       // 1-based 语句内行号（0 表示未知）
    int32_t column = 0;     // 1-based 列号（0 表示未知）
    int32_t length = 0;     // 错词高亮长度（caret '^' 计数）
    std::string subtype;    // 如 "SYNTAX_ERROR" / "COLUMN_NOT_FOUND" / "TABLE_NOT_FOUND"
    std::string offending;  // DuckDB ExtraInfo["name"]
    std::string candidates; // DuckDB ExtraInfo["candidates"]（Did-You-Mean 候选）
};
using SqlErrorDiagnostic = SqlErrorLocation;

struct Error {
    ErrorCode code = ErrorCode::InternalError;
    std::string message; // 面向用户的简体中文说明
    std::string detail;  // 可选技术细节（如底层引擎报错）
    std::optional<SqlErrorLocation> sql_location = std::nullopt; // 可选 SQL 精准行列定位与候选修正

    static Error make(ErrorCode c, std::string msg, std::string det = {},
                      std::optional<SqlErrorLocation> loc = std::nullopt) {
        return Error{c, std::move(msg), std::move(det), std::move(loc)};
    }

    [[nodiscard]] std::string full_message() const {
        if (detail.empty()) {
            return message;
        }
        return message + "（详情: " + detail + "）";
    }
};

template <typename T>
class Result {
public:
    Result(T val) : storage_(std::in_place_index<0>, std::move(val)) {}
    Result(Error err) : storage_(std::in_place_index<1>, std::move(err)) {}

    static Result ok(T val) { return Result(std::move(val)); }
    static Result err(Error e) { return Result(std::move(e)); }
    static Result err(ErrorCode c, std::string msg, std::string det = {}) {
        return Result(Error::make(c, std::move(msg), std::move(det)));
    }

    [[nodiscard]] bool has_value() const noexcept { return storage_.index() == 0; }
    [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }

    [[nodiscard]] T& value() & { return std::get<0>(storage_); }
    [[nodiscard]] const T& value() const& { return std::get<0>(storage_); }
    [[nodiscard]] T&& value() && { return std::get<0>(std::move(storage_)); }

    [[nodiscard]] T* operator->() { return &value(); }
    [[nodiscard]] const T* operator->() const { return &value(); }
    [[nodiscard]] T& operator*() & { return value(); }
    [[nodiscard]] const T& operator*() const& { return value(); }
    [[nodiscard]] T&& operator*() && { return std::move(value()); }

    [[nodiscard]] const Error& error() const& { return std::get<1>(storage_); }
    [[nodiscard]] Error&& error() && { return std::get<1>(std::move(storage_)); }

    template <typename U>
    [[nodiscard]] T value_or(U&& fallback) const& {
        return has_value() ? value() : static_cast<T>(std::forward<U>(fallback));
    }

private:
    std::variant<T, Error> storage_;
};

template <>
class Result<void> {
public:
    Result() : ok_(true) {}
    Result(Error err) : ok_(false), error_(std::move(err)) {}

    static Result ok() { return Result(); }
    static Result err(Error e) { return Result(std::move(e)); }
    static Result err(ErrorCode c, std::string msg, std::string det = {}) {
        return Result(Error::make(c, std::move(msg), std::move(det)));
    }

    [[nodiscard]] bool has_value() const noexcept { return ok_; }
    [[nodiscard]] explicit operator bool() const noexcept { return ok_; }
    [[nodiscard]] const Error& error() const& { return error_; }
    [[nodiscard]] Error&& error() && { return std::move(error_); }

private:
    bool ok_ = true;
    Error error_{ErrorCode::Ok, {}, {}};
};

} // namespace aurry

#define AURRY_CONCAT_INNER(a, b) a##b
#define AURRY_CONCAT(a, b) AURRY_CONCAT_INNER(a, b)

#define AURRY_TRY(var, expr)                                                   \
    auto AURRY_CONCAT(_aurry_res_, __LINE__) = (expr);                         \
    if (!AURRY_CONCAT(_aurry_res_, __LINE__).has_value()) {                    \
        return AURRY_CONCAT(_aurry_res_, __LINE__).error();                    \
    }                                                                          \
    auto var = std::move(AURRY_CONCAT(_aurry_res_, __LINE__)).value()

#define AURRY_TRY_VOID(expr)                                                   \
    do {                                                                       \
        auto AURRY_CONCAT(_aurry_vres_, __LINE__) = (expr);                    \
        if (!AURRY_CONCAT(_aurry_vres_, __LINE__).has_value()) {               \
            return AURRY_CONCAT(_aurry_vres_, __LINE__).error();               \
        }                                                                      \
    } while (false)
