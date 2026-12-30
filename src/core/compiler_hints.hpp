#pragma once

#include <utility>

// ============================================================================
// Portable C++26 Compiler Hints (Verified Clean on Apple Clang 16 / GCC / MSVC)
// ============================================================================
// Note: Apple Clang 16.0.0 does not yet support C++23 [[assume(...)]] without
// emitting -Wunknown-attributes. Wrap __builtin_assume / __assume cleanly so
// all builds compile with zero warnings under -Wall -Wextra -Wpedantic.

#if defined(__clang__)
#    if __has_builtin(__builtin_assume)
#        define AURRY_ASSUME(cond) __builtin_assume(cond)
#    else
#        define AURRY_ASSUME(cond) ((void)0)
#    endif
#elif defined(_MSC_VER)
#    define AURRY_ASSUME(cond) __assume(cond)
#elif defined(__GNUC__) && (__GNUC__ >= 13)
#    define AURRY_ASSUME(cond) __attribute__((assume(cond)))
#else
#    define AURRY_ASSUME(cond) ((void)0)
#endif

namespace aurry {

[[noreturn]] inline void unreachable() noexcept {
#if defined(__cpp_lib_unreachable) && __cpp_lib_unreachable >= 202202L
    std::unreachable();
#elif defined(__clang__) || defined(__GNUC__)
    __builtin_unreachable();
#elif defined(_MSC_VER)
    __assume(false);
#else
    std::terminate();
#endif
}

} // namespace aurry
