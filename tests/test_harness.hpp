#pragma once

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace aurry::test {

struct TestRegistry {
    int passed = 0;
    int failed = 0;

    static TestRegistry& instance() {
        static TestRegistry reg;
        return reg;
    }
};

} // namespace aurry::test

#define AURRY_EXPECT_TRUE(cond)                                                \
    do {                                                                       \
        if (cond) {                                                            \
            ++aurry::test::TestRegistry::instance().passed;                    \
        } else {                                                               \
            ++aurry::test::TestRegistry::instance().failed;                    \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__              \
                      << " 预期为真: " #cond << "\n";                          \
        }                                                                      \
    } while (false)

#define AURRY_EXPECT_FALSE(cond) AURRY_EXPECT_TRUE(!(cond))

#define AURRY_EXPECT_EQ(a, b)                                                  \
    do {                                                                       \
        const auto& _lhs = (a);                                                \
        const auto& _rhs = (b);                                                \
        if (_lhs == _rhs) {                                                    \
            ++aurry::test::TestRegistry::instance().passed;                    \
        } else {                                                               \
            ++aurry::test::TestRegistry::instance().failed;                    \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__              \
                      << " 预期相等: " #a " == " #b << " (实际: [" << _lhs     \
                      << "] vs [" << _rhs << "])\n";                           \
        }                                                                      \
    } while (false)

inline int aurry_test_summary(const char* suite_name) {
    auto& reg = aurry::test::TestRegistry::instance();
    std::cout << "[" << suite_name << "] 通过 " << reg.passed << " 项, 失败 " << reg.failed
              << " 项\n";
    return reg.failed == 0 ? 0 : 1;
}
