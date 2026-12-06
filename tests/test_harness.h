// SPDX-License-Identifier: BSD-2-Clause
#pragma once

#include <cstddef>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace psdtest {

class Context {
public:
    void check(bool condition, const char* expression, const char* file,
               int line) {
        ++checks_;
        if (!condition) {
            fail("check failed: " + std::string(expression), file, line);
        }
    }

    template <typename A, typename B>
    void checkEqual(const A& actual, const B& expected, const char* expression,
                    const char* file, int line) {
        ++checks_;
        if (!(actual == expected)) {
            std::ostringstream message;
            message << expression << ": actual [" << actual << "] expected ["
                    << expected << "]";
            fail(message.str(), file, line);
        }
    }

    void fail(const std::string& message, const char* file, int line) {
        ++failures_;
        std::ostringstream output;
        output << "    " << file << ":" << line << ": " << message << "\n";
        messages_ += output.str();
    }

    /// Compare two byte buffers and report the first difference with its
    /// offset. Used by the eager-vs-lazy channel equivalence tests, where a
    /// size-only check would hide a shifted row.
    void checkBytes(std::span<const std::byte> actual,
                    std::span<const std::byte> expected,
                    const char* expression, const char* file, int line) {
        ++checks_;
        if (actual.size() != expected.size()) {
            std::ostringstream message;
            message << expression << ": actual size [" << actual.size()
                    << "] expected [" << expected.size() << "]";
            fail(message.str(), file, line);
            return;
        }
        for (std::size_t index = 0; index < actual.size(); ++index) {
            if (actual[index] != expected[index]) {
                std::ostringstream message;
                message << expression << ": byte " << index << " is ["
                        << static_cast<int>(actual[index])
                        << "] expected ["
                        << static_cast<int>(expected[index]) << "]";
                fail(message.str(), file, line);
                return;
            }
        }
    }

    [[nodiscard]] int checks() const noexcept { return checks_; }
    [[nodiscard]] int failures() const noexcept { return failures_; }
    [[nodiscard]] const std::string& messages() const noexcept {
        return messages_;
    }

    std::string name;

private:
    int checks_ = 0;
    int failures_ = 0;
    std::string messages_;
};

using TestFunction = void (*)(Context&);

struct TestCase {
    const char* name;
    TestFunction function;
};

std::vector<TestCase>& registry();

struct Registrar {
    Registrar(const char* name, TestFunction function);
};

} // namespace psdtest

#define PSD_TEST(name)                                                         \
    static void name(psdtest::Context& ctx);                                   \
    static const psdtest::Registrar name##_registrar(#name, &name);            \
    static void name(psdtest::Context& ctx)

#define CHECK(ctx, condition)                                                  \
    (ctx).check(static_cast<bool>(condition), #condition, __FILE__, __LINE__)

#define CHECK_EQ(ctx, actual, expected)                                        \
    (ctx).checkEqual((actual), (expected), #actual " == " #expected, __FILE__,  \
                     __LINE__)

#define CHECK_BYTES_EQ(ctx, actual, expected)                                  \
    (ctx).checkBytes((actual), (expected), #actual " == " #expected, __FILE__, \
                     __LINE__)

#define REQUIRE(ctx, condition)                                                \
    do {                                                                       \
        CHECK(ctx, condition);                                                 \
        if (!(condition)) {                                                    \
            return;                                                            \
        }                                                                      \
    } while (false)
