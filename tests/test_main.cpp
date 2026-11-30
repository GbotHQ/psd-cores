// SPDX-License-Identifier: BSD-2-Clause
#include "test_harness.h"

#include <algorithm>
#include <cstdio>
#include <exception>

namespace psdtest {

std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

Registrar::Registrar(const char* name, TestFunction function) {
    registry().push_back(TestCase{name, function});
}

} // namespace psdtest

int main() {
    auto& cases = psdtest::registry();
    std::sort(cases.begin(), cases.end(),
              [](const auto& left, const auto& right) {
                  return std::string(left.name) < std::string(right.name);
              });

    int failed = 0;
    int totalChecks = 0;
    for (const auto& testCase : cases) {
        psdtest::Context context;
        context.name = testCase.name;
        try {
            testCase.function(context);
        } catch (const std::exception& error) {
            context.fail(std::string("uncaught exception: ") + error.what(),
                         __FILE__, 0);
        } catch (...) {
            context.fail("uncaught non-standard exception", __FILE__, 0);
        }
        totalChecks += context.checks();
        if (context.failures() != 0) {
            ++failed;
            std::printf("FAIL %s (%d checks)\n", testCase.name,
                        context.checks());
            std::fputs(context.messages().c_str(), stdout);
        } else {
            std::printf("ok   %s (%d checks)\n", testCase.name,
                        context.checks());
        }
    }
    std::printf("%zu tests, %d failed, %d checks\n", cases.size(), failed,
                totalChecks);
    return failed == 0 ? 0 : 1;
}
